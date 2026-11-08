# 2. Identity vs. work — the two hash-shaped things

In Bitcoin Core these are one object. `hash = SHA256d(header)` names the block
*and* proves it, and `CheckProofOfWork(block.GetHash(), nBits, params)` is a
pure function of 80 bytes. Almost every simplification in Core's consensus code
descends from that coincidence.

In BNG they are two different values, produced by two different functions, one
of which is not even local.

## A. Identity — `CBlockHeader::GetHash()`

```cpp
// src/primitives/block.cpp
uint256 CBlockHeader::GetHash() const
{
    return (HashWriter{} << *this).GetHash();
}
```

Pure, cheap, total over the 119-byte serialization. Used for:

| use | site |
|---|---|
| block index key | `m_block_index.find(hash)` in `AcceptBlockHeader()` |
| parent link | `hashPrevBlock` chaining in `CheckHeadersAreContinuous()` |
| locators / `inv` / `getdata` | `LocatorEntries()`, `RemoveBlockRequest()`, `mapBlockSource` |
| headerssync commitments | `m_hasher(current.GetHash()) & 1` |
| CTAM branch registry key | `g_verification_branches[{endpoint, header.GetHash().ToString()}]` |
| CTAM trunk checkpoint | `CtamTrunkMatchesBlock(status, height, hash, ctx)` |

It is **never compared against a target**. Grep for it and every hit is a lookup,
a link, or a log line.

## B. Work — the CTA-SHA256 digest

Not a method on the header. It is produced by the CTAM daemon, from a message
built out of the header, replayed against a specific CTAM context state:

```cpp
// src/node/ctam_miner.cpp — VerifyHeaderOnce()
const CtamHeaderMiningWork work = BuildHeaderWork(header);
const auto result{post_on_observed_generation(work.work_bytes, difficulty, clone_from)};
//                                            ^^^^^^^^^^^^^^^  ^^^^^^^^^^  ^^^^^^^^^^
//                                            the header bytes | the tuple | the CTAM state
```

`result.digest` is the work hash. Three inputs, only one of which is the header:

1. `work_bytes` — the serialized header (nonce in the trailing 4 bytes, which is
   why `nHeight` sits *before* `nNonce` in the serialization).
2. `difficulty` — `BuildCtamDifficulty(expected)`, the **trusted** tuple.
3. `clone_from` — a CTAM branch representing the parent's context state.

Change (3) and you get a different digest for the same header bytes. That single
fact is the source of every structural difference from Core in this codebase:

- PoW cannot run inside `LoadBlockIndexGuts` (no tip, no backend, no trunk).
- PoW cannot be checked on a header that connects to nothing we hold.
- PoW can fail for reasons that are *our* fault, hence the three-valued result.
- PoW is not idempotent-cheap, hence the S3 prefilter that gates access to it.

The target comparison itself is still Core's, and stays byte-order-compatible
with it:

```cpp
// src/pow.cpp
bool CheckProofOfWorkImpl(uint256 hash, unsigned int nBits, const Consensus::Params& params)
{
    auto bnTarget{DeriveTarget(nBits, params.powLimit)};
    if (!bnTarget) return false;
    if (UintToArith256(hash) > bnTarget) return false;
    return true;
}
```

and the daemon-side counterpart:

```cpp
// src/node/ctam_miner.cpp
bool DigestMeetsTarget(const std::array<unsigned char, CtamRestClient::OUTPUT_SIZE>& digest, unsigned int bits)
{
    arith_uint256 target;
    bool negative{false}, overflow{false};
    target.SetCompact(bits, &negative, &overflow);
    if (negative || overflow || target == 0) {
        // Unreachable while ContextualCheckBlockHeader binds nBits to the expected schedule ...
        throw std::runtime_error("CTAM energy difficulty encodes an invalid target");
    }
    return UintToArith256(uint256{digest}) <= target;
}
```

> A CTA-SHA256 digest is a **little-endian** 256-bit integer — byte 0 least
> significant — exactly how Core reads a block hash through `UintToArith256`.
> BNG and the daemon once *both* compared big-endian, agreed with each other,
> and looked correct. Changing this changes the accepted digest set, so it moves
> in lockstep with the daemon.

Two subtly different entry points, both live:

```cpp
bool DigestMeetsTarget(digest, bits);                    // used inside the CTAM lineage replay
bool CheckProofOfWork(uint256 hash, unsigned int nBits, const Consensus::Params&);  // used by the final rule
```

`DigestMeetsTarget` is used when re-proving *already-accepted* index headers
during a lineage rebuild (`replay_known_lineage`), where the header's own fields
are trusted because they were checked when the block was accepted:

```cpp
// These headers come from the block index, so they were already checked against
// their own period's requirement when accepted. Their fields are trusted here,
// which is why this path may build difficulty from the header -- unlike the candidate below.
const CBlockHeader known_header{(*it)->GetBlockHeader()};
const auto known_work{BuildCtamHeaderMiningWork(known_header)};
const auto known_result{post_on_observed_generation(known_work.work_bytes, BuildCtamDifficulty(known_header), clone_from)};
if (!known_result.branch_kept || known_result.branch_key == 0 ||
    !DigestMeetsTarget(known_result.digest, known_header.nBits)) { throw VerificationStateError(...); }
```

The trusted/untrusted distinction is spelled out in the header doc:

```cpp
// src/node/ctam_miner.h
//! Build the CTAM difficulty tuple from a header's own fields.
//!
//! Only sound where the header is already trusted: a block template this node
//! built, or a header already accepted into the block index. Header
//! *verification* must use the WorkRequirements overload instead -- a header off
//! the wire is a claim, not an authority.
CTAMDifficultyTriple BuildCtamDifficulty(const CBlockHeader& header);

//! Build the CTAM difficulty tuple from the trusted period requirement.
CTAMDifficultyTriple BuildCtamDifficulty(const WorkRequirements& expected);
```

## C. Where the Core idiom survives

`CheckProofOfWork(block.GetHash(), nBits, params)` — identity hash against a
target — still appears, and every remaining site is a **test fixture mining a
simulated chain**, never consensus:

```
src/test/util/mining.cpp:68              while (!CheckProofOfWork(block.GetHash(), block.nBits, params.GetConsensus())) {
src/test/headers_sync_chainwork_tests.cpp:31
src/test/blockencodings_tests.cpp:54,285
src/test/fuzz/p2p_headers_presync.cpp:148
src/test/fuzz/pow.cpp:83                 CheckProofOfWorkImpl(...)
src/test/fuzz/integer.cpp:72
```

These build headers whose *identity* hash happens to meet a target, so unit
tests can produce "valid-looking" chains without a CTAM daemon. Reading one of
these as a statement about consensus is the single easiest mistake to make in
this tree.

The fuzz bypass in the production function is worth knowing about for the same
reason:

```cpp
// src/pow.cpp
// Bypasses the actual proof of work check during fuzz testing with a simplified validation
// checking whether the most significant bit of the last byte of the hash is set.
bool CheckProofOfWork(uint256 hash, unsigned int nBits, const Consensus::Params& params)
{
    if (EnableFuzzDeterminism()) return (hash.data()[31] & 0x80) == 0;
    return CheckProofOfWorkImpl(hash, nBits, params);
}
```

## D. Where Core's stateless check *used* to run

```cpp
// src/node/blockstorage.cpp — LoadBlockIndexGuts()
// No proof-of-work recheck here. Core's stateless
// CheckProofOfWork(hash, nBits) has no BNG equivalent: the
// proof is a CTA-SHA256 replay against CTAM state, which this
// loop has neither (no tip, no backend, no trunk) and could not
// acquire without breaking the leveldb iteration.
//
// The replacement is RecheckRecentBlockProofs() (validation.h),
// run once at startup after the trunk reconcile.
pcursor->Next();
```

The replacement checks *more* over *fewer* blocks — the full rule instead of one
field, bounded by CTAM's rewind runway:

```cpp
// src/validation.cpp — RecheckRecentBlockProofs()
rewind_runway = backend->SharedClient()->Status().rewind_usable_depth;
LOCK(cs_main);
int depth{nblocks <= 0 ? tip->nHeight : std::min(nblocks, tip->nHeight)};
if (static_cast<uint64_t>(depth) > rewind_runway + 1) {
    depth = static_cast<int>(rewind_runway) + 1;
}
// Oldest-first: each header's verification branch becomes the next one's clone source ...
for (const CBlockIndex* pindex : to_check) {
    const WorkRequirements expected{ExpectedWorkRequirements(pindex->pprev, header, consensusParams)};

    // The header half of the rule first: it is pure, so a mismatch here is
    // unambiguous index corruption and costs no daemon round-trip.
    if (!CheckHeaderProofOfWork(header, expected, consensusParams)) {
        return {RecentProofRecheckStatus::INVALID, checked, ...};
    }
    const node::CtamVerificationResult result{backend->VerifyHeader(...)};
    ...
}
```

Same three-valued shape as S7c, one level up:

```cpp
enum class RecentProofRecheckStatus { OK, CANNOT_TELL, INVALID };
```

`CANNOT_TELL` explicitly does not abort startup.
