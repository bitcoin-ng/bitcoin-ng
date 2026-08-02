DEPRECATED: This document is retired. It is preserved for historical context only. The current rule is that a block's identity *is* its proof-of-work hash, and there is no separate identity hash.


# GIP-0003: A block's identity *is* its proof-of-work hash

**Status: decided.** This document supersedes the earlier "two hashes, keep them
separate" position that lived at this path. That position is retired, not
qualified. Everything below is the current rule.

---

## 1. Decision

`CBlockHeader::GetHash()` is **removed**. There is no member function that
names a block from header bytes alone.

A BNG block is identified by its **CTA-SHA256 digest** — the same digest that
proves its work:

```text
block id == proof-of-work hash == CTA-SHA256(serialized header, parent CTAM state)
```

The replacement API is `GetPowHash(...)`, and its signature is the CTAM call's
signature, because that is what it is: the header bytes plus everything CTAM
needs to run them. It is applied globally; the name changes at every call site
so that no reader can mistake the new thing for the old one.

The SHA256d "identity hash" does **not** disappear from the codebase. It
disappears from *blocks*. It keeps every other job it already has — transaction
ids, merkle roots, filter headers, message checksums, and one new, explicitly
local job described in §5. What is gone is the idea that a block has a cheap
name of its own, separate from its proof.

### 1.1 Why the old split was wrong

The old model said: identity is SHA256d over the header, proof is CTA-SHA256,
and the two must be carefully kept apart everywhere. That model generated six
risks (R1–R6 in the previous revision of this file), four of them HIGH and
OPEN. They were not six independent bugs. They were one bug, restated six
times:

> Bitcoin Core's entire admission, relay, and anti-DoS design rests on the
> property that **you cannot name a block without having done its work.** BNG
> broke that property and then tried to re-establish it by auditing every
> inherited call site.

That audit is unbounded. Every `min_pow_checked=true`, every "already known
header" shortcut, every compact-block fast path, every future backport from
upstream is a fresh opportunity to reintroduce the same class of bug, because
upstream code is *written* against the invariant we removed. Keeping a cheap
block name that anyone can compute means keeping an object that looks like a
verified block, indexes like a verified block, and costs nothing to forge.

Restoring the invariant deletes the class. Under this decision, an unverified
header is not a block with a pending check — it is a **nameless byte string**.
It cannot be a map key, cannot be relayed, cannot be an inv, cannot be a parent
link, and cannot be "already known". The audit that R1–R6 demanded is replaced
by a type-level fact.

### 1.2 What this costs

Identity stops being locally computable. Naming a block requires the parent's
CTAM state, therefore requires the parent, therefore requires ancestry back to
genesis. Everything in §7–§9 follows from that one sentence: the header
pipeline becomes strictly sequential and parent-anchored, `headerssync`'s
two-phase design loses its premise, reindex becomes an ordered forward walk,
and genesis hashes must be re-derived.

These are consequences with defined implementations, listed in §11. None of
them is an open design question.

---

## 2. What a block id is, precisely

```text
id(B) = CTA-SHA256( serialize(B.header), ctam_state(parent(B)),
                    scheduled context size, scheduled minor rounds )
```

The three "parameters" are not free variables:

- `serialize(B.header)` is the 119-byte BNG header
  ([`src/crypto/ctam_mining.cpp:28`](../../../../../src/crypto/ctam_mining.cpp)),
  which already carries `nBits`, `nMajorWorkCtxSize` and `nMinorWorkRounds` as
  serialized fields ([`src/primitives/block.h:42`](../../../../../src/primitives/block.h)).
- The context size and round count handed to the daemon out of band come from
  the **trusted** `WorkRequirements` for the parent's period
  ([`src/pow.h`](../../../../../src/pow.h)), and a header whose own fields
  disagree with that tuple is rejected before any digest is requested (§7).
  So on the accepted set, the out-of-band values *equal* the header's fields.
- `ctam_state(parent(B))` is determined by the parent, which `hashPrevBlock`
  names, recursively back to genesis.

### 2.1 Determinism

Identity is still a deterministic function of the header bytes and the chain
they extend. `hashPrevBlock` pins the parent id; collision resistance pins the
parent header; induction pins the whole ancestry and therefore the CTAM state.
Two distinct chains cannot produce the same id for different content without a
CTA-SHA256 collision.

What changed is *computability*, not well-definedness: the function is no
longer evaluable from the header alone.

### 2.2 Identity exists only for headers that pass the pure work-field check

The digest is computed with the trusted tuple, never with the header's claims.
A header whose `nBits`, `nMajorWorkCtxSize` or `nMinorWorkRounds` differs from
the trusted tuple is rejected by the pure half of `CheckHeaderProofOfWork`
before CTAM is touched. Such a header is never named. Identity is therefore a
total function on the set of headers that (a) connect to a block we hold and
(b) carry the correct work triple — and undefined, deliberately, everywhere
else.


---

## 3. `GetHash()` is removed — the replacement API

### 3.1 Deleted

```cpp
// src/primitives/block.h:73 — DELETED
uint256 CBlockHeader::GetHash() const;
```

Deleting it is also the refactor's discovery mechanism: the compiler enumerates
every site that assumed a locally computable block name. A conservative regex
finds ≈115 candidate sites in 38 files (`src/net_processing.cpp` 14,
`src/test/bloom_tests.cpp` 11, `src/blockencodings*` 10, `src/validation.cpp` 6,
`src/headerssync.cpp` 4 …), but the compiler's list is the authoritative one.

### 3.2 Added — naming and verifying are one act

```cpp
// src/node/ctam_miner.h
struct CtamPowHashResult {
    CtamVerificationStatus status;   // VALID | INVALID_HEADER | BRANCH_STATE_MISMATCH
                                     // | TRUNK_MOVED | BACKEND_UNAVAILABLE
    uint256 pow_hash;                // set iff status == VALID — this is the block id
    std::string problem_code;
    std::string detail;
    explicit operator bool() const { return status == CtamVerificationStatus::VALID; }
};

//! Compute a block's identity, which is its proof-of-work hash.
//!
//! Fallible by nature: the digest needs the parent's CTAM state, so a header we
//! cannot anchor yields BRANCH_STATE_MISMATCH — *cannot tell*, never *invalid*.
//! A VALID result means all three work fields matched `expected`, the digest was
//! computed with `expected` (not with the header's claims), and it met
//! target(expected.nBits). Only then does the block have a name.
CtamPowHashResult GetPowHash(const CBlockHeader& header,
                             const WorkRequirements& expected,
                             const CtamParentAnchor& parent,
                             const Consensus::Params& params);
```

`CtamMiningBackend::VerifyHeader` becomes `CtamMiningBackend::GetPowHash` and
returns the digest it already computes; its existing parameter pack
(`expected_parent_height`, `expected_parent_hash`, `expected_parent_context_size`,
`expected_parent_index`, `active_tip_index`) collapses into `CtamParentAnchor`.
`CtamSolvedHeader::digest` ([`src/node/ctam_miner.h`](../../../../../src/node/ctam_miner.h))
is likewise no longer a by-product of mining — it *is* the mined block's id.

There is no zero-argument overload, no cached-on-the-header variant, and no
"compute it later" mode. The three-status-out-of-five failure modes are the
point: a name may be unavailable, and unavailable is not invalid.

`CheckHeaderProofOfWork(header, expected, work_hash, params)`
([`src/pow.h`](../../../../../src/pow.h)) is unchanged and stays pure — no
chain, no lock, no daemon. `GetPowHash` calls it; the result of that call is
what gates whether a `pow_hash` is handed back.

### 3.3 `min_pow_checked` and friends are deleted, not renamed

```cpp
// before
bool ProcessNewBlockHeaders(std::span<const CBlockHeader> headers, bool min_pow_checked, ...);
bool AcceptBlock(..., bool min_pow_checked);
bool AcceptBlockHeader(const CBlockHeader&, ..., bool min_pow_checked);

// after
struct NamedHeader { CBlockHeader header; uint256 pow_hash; };  // pow_hash proves itself
bool ProcessNewBlockHeaders(std::span<const NamedHeader> headers, ...);
bool AcceptBlock(...);                    // the block's header is already indexed
bool AcceptBlockHeader(const NamedHeader&, ...);
```

The old boolean asserted something its producers had not established. Its
replacement is the 32 bytes themselves: a caller that has a `pow_hash` did the
work, because there is no other way to obtain one. `headerssync`'s
`pow_validated_headers` field disappears together with `headerssync` (§9.2).

### 3.4 Reading an id is not computing one

`CBlockIndex::GetBlockHash()` stays exactly as it is — it dereferences
`phashBlock`, the block-index map key. It is a *lookup*, costs nothing, and is
the correct source for almost every site that used to call `header.GetHash()`.

This is the shape of the global refactor, and it is much smaller than it first
looks: **almost no call site needs to compute a hash; it needs to know one.**
Most sites take the id from a `CBlockIndex`, from the message that carried the
block, or from a new parameter threaded down from the entry point that computed
it. §6 lists the few places that genuinely compute.

---

## 4. Vocabulary

| Term | Meaning |
|---|---|
| **block id** / **PoW hash** | The CTA-SHA256 digest. One thing, two names for the same 32 bytes. Prefer *block id* when talking about naming, *PoW hash* when talking about the target comparison. |
| **identity hash** | SHA256d (`HashWriter`) over some serialized object. Still the right tool for everything in §5. **No longer applies to blocks.** |
| **header preimage id** | SHA256d over the 119 header bytes: a purely local cache key (§5.9). Never a block id, never on the wire, never a consensus map key. |

`GetHash()` as a bare name on a block-shaped object is gone from the codebase;
`nMinorWorkRounds` stays a consensus constant; `WorkRequirements` stays the
trusted tuple. None of that changes.

---

## 5. Where the SHA256d identity hash remains — the explicit list

Every entry here keeps `HashWriter`/SHA256d and is untouched by this decision,
except where noted that a block id now appears as an *input*.

1. **Transaction ids.** `CTransaction::GetHash()` (txid) and
   `GetWitnessHash()` (wtxid). Unchanged in definition and in every use:
   mempool keys, inv, `getdata`, orphan maps, `SaltedTxidHasher`, fee
   estimation, wallet.
2. **Merkle roots.** `BlockMerkleRoot` / `BlockWitnessMerkleRoot` over txids,
   and the segwit witness commitment in the coinbase. The merkle tree is
   SHA256d over transaction identity hashes and never touches CTAM.
3. **Merkle proofs.** `CMerkleBlock`, `CPartialMerkleTree`, `gettxoutproof`
   ([`src/rpc/txoutproof.cpp`](../../../../../src/rpc/txoutproof.cpp)). The
   proof's internal hashing is SHA256d; the block it refers to is named by its
   block id.
4. **`hashHistoryMMRRoot`.** Currently reserved and always null
   ([`src/node/miner.cpp:179`](../../../../../src/node/miner.cpp)). When
   implemented: its **leaves are block ids** (PoW hashes), its internal node
   hashing is SHA256d. Recording this now so the field is not later mistaken
   for a second block-naming scheme.
5. **BIP157/158 block filters.** The filter's own hash and the filter *header*
   chain are SHA256d ([`src/blockfilter.cpp`](../../../../../src/blockfilter.cpp)).
   Filters are keyed by block id, and the filter-index db likewise.
6. **BIP152 short ids.** SipHash-2-4 keyed from the block id and the nonce
   ([`src/blockencodings.cpp`](../../../../../src/blockencodings.cpp)). The
   short-id function is unchanged; the key material is now a PoW hash. See
   §9.3 for the ordering consequence.
7. **P2P framing.** Message checksums, `CNetMessage` hashing, and the handshake
   are SHA256d over payload bytes. Unrelated to block naming.
8. **Script, signature and address hashing.** `Hash160`, script hashes,
   `SignatureHash`, BIP340/341 tagged hashes, HD key derivation, descriptor
   checksums, `CDBWrapper` obfuscation keys, `SaltedOutpointHasher`. All
   unchanged; none of them ever named a block.
9. **The header preimage id (new, local only).**
   ```cpp
   // src/primitives/block.h — NOT a block identifier.
   //! SHA256d over the serialized header bytes. Identifies the *preimage* we
   //! would hand CTAM, not the block those bytes would become. Local caches
   //! only: seen-header dedupe, recently-rejected sets, log lines for headers
   //! that have no id yet. Never serialized to disk, never sent on the wire,
   //! never a key in the block index.
   uint256 GetHeaderPreimageId(const CBlockHeader& header);
   ```
   This is the *only* new use of SHA256d on a block header, and it exists for
   one reason: dedupe before spending CTAM work (§8). It is deliberately not
   named `hash`, not a member function, and not the same type of thing as a
   block id.
10. **Signet block signing.** If signet is retained, the signed message digest
    stays a SHA256d over the modified header serialization
    ([`src/signet.cpp`](../../../../../src/signet.cpp)); the block it commits
    to is named by its block id.

---

## 6. Where a PoW hash is *computed* — the exhaustive list

These are the only places in the node that call `GetPowHash`. Everywhere else
reads an id from a `CBlockIndex`, a P2P message, an RPC argument, or a
parameter.

| # | Site | Anchor for the parent state |
|---|---|---|
| 1 | `HEADERS` message processing, per header, in order (`src/net_processing.cpp`) | the known parent, then each header just accepted |
| 2 | `cmpctblock` header, before any reconstruction (`src/net_processing.cpp`) | the announced parent |
| 3 | A `block` message whose header was never accepted (rare; normally the id is already known) | the known parent |
| 4 | `submitblock` / `generateblock` / `getblocktemplate` submissions (`src/rpc/mining.cpp`) | the active tip's branch |
| 5 | The internal miner — the digest comes back from the solve (`src/node/ctam_miner.cpp`), no separate call | the tip it mined on |
| 6 | Startup genesis self-check (`src/init.cpp` / chainparams validation) | the freshly seeded zero context |
| 7 | Reindex / `loadblock` import, in ancestry order (`src/node/blockstorage.cpp`) | the previously replayed block |
| 8 | Test and fuzz fixtures (§10) | fixture-defined |

Sites 1–4 and 7 are the only ones an adversary can drive. Site 6 runs once.

---

## 7. The header arrival pipeline

Ordered, and the order is the anti-DoS argument. Steps 1–4 are free; step 5 is
the only one that spends CTAM work.

```text
1. Preimage dedupe        GetHeaderPreimageId(header) in the seen/rejected cache?
                          -> already known: reuse the cached id or the cached rejection. Stop.

2. Parent lookup          LookupBlockIndex(header.hashPrevBlock)
                          -> unknown: the header has no id and cannot be stored.
                             Discard it, send getheaders. Not misbehaviour. Stop.

3. Trusted tuple          expected = GetNextWorkRequirements(parent, &header, params)
                          -> the parent is in the index, so this is the exact tuple
                             for this candidate, including min-difficulty networks.

4. Pure checks            CheckHeaderProofOfWork(header, expected, params)   // fields bind
                          + timestamp / MTP / version checks
                          -> mismatch: invalid, punish, cache the rejection. Stop.
                             No CTAM call was made.

5. Name it                GetPowHash(header, expected, parent_anchor, params)
                          -> VALID:                 id = result.pow_hash
                          -> INVALID_HEADER:        digest missed target -> invalid, punish
                          -> BRANCH_STATE_MISMATCH: cannot tell -> no punishment, retry later
                          -> TRUNK_MOVED / BACKEND_UNAVAILABLE: fail closed, no punishment

6. Index it               AcceptBlockHeader({header, id}) under key = id
                          -> the next header in the batch now has an indexed parent,
                             so step 2 succeeds for it and step 3 is exact.
```

Two properties fall out of this order:

- **Sequential naming makes the parent always available.** Step 6 indexes each
  header before the next is processed, so step 3 never has to guess a period
  tuple for an unindexed parent.
  `GetBranchPeriodWorkRequirementsForHeaderBatch`
  ([`src/pow.h`](../../../../../src/pow.h)) remains correct but is no longer
  *required*: it was a way to obtain a tuple without the immediate parent, and
  the pipeline now always has the immediate parent. Its `fPowAllowMinDifficultyBlocks`
  carve-out disappears with it, because step 3 passes the candidate's own
  `nTime` to `GetNextWorkRequirements` exactly as `ContextualCheckBlockHeader`
  does. Keep it only if measurement (§11, P9) shows the batch shortcut pays.
- **Cannot-tell is structurally distinct from invalid.** Steps 2 and 5's
  `BRANCH_STATE_MISMATCH` are "we do not know", and neither punishes. Only
  steps 4 and 5-`INVALID_HEADER` punish, and both are decisions we reached with
  a tuple we derived ourselves.

---

## 8. The cost argument

Under the old model the honest node had to answer "how do we avoid spending
CTAM work on junk?" with an audit. Under this one it is arithmetic.

**Per punished peer, per batch: at most one digest.** A batch is processed in
order and aborts at the first failure. Step 4 costs nothing. A header that
reaches step 5 and misses its target is *provably* invalid — we derived the
target ourselves — so the peer is punished immediately and the remaining
headers are never touched. A liar's fabricated continuation costs it a batch
and costs us one digest.

**Per honest peer: one digest per header we accept**, which is chain work the
node has to do regardless, since CTAM state at the tip only exists by replaying
every ancestor.

**Headers we have seen before: zero digests**, via the preimage cache (step 1)
and the block index. This is why §5.9 exists.

**Long low-work chains** — the attack `headerssync` was built for — are handled
by a *pure* prefilter that runs before any digest is spent. Treat the batch as
a tentative ordered run (its true linkage is unknown until the digests exist),
derive heights from the known parent, evaluate the difficulty schedule from
timestamps and heights, check each header's triple against that schedule, and
accumulate the claimed work. If the batch cannot bring the peer's chain past
our tip's `nChainWork`, we simply do not follow it: no digests, no punishment,
no stored state. The prefilter is only ever used to *decline to spend work*, so
its tentative-linkage assumption is safe; it never accepts and never punishes.
On `fPowAllowMinDifficultyBlocks` networks it is skipped.

Absolute per-digest cost (wall-clock at context size 27, batch throughput,
IBD projections) is **not asserted here**. It is a measurement task, P9 in §11.

---

## 9. Consequences by subsystem

### 9.1 Block index and storage

- The map key in `BlockManager::m_block_index` is the block id. Unchanged
  mechanically; the values are now digests.
- New side map, in-memory, rebuilt at load: `preimage id -> CBlockIndex*`, so a
  re-sent known header is recognised without a CTAM call. 32 bytes per header;
  never persisted, never consensus.
- The block-index database, undo files, `txindex`, and the filter indexes are
  all keyed by block id and need only plumbing changes.
- `CBlock::ToString()` ([`src/primitives/block.cpp`](../../../../../src/primitives/block.cpp))
  cannot print `GetHash()`. It prints `hashPrevBlock` and the preimage id,
  labelled as such. Log lines about headers that have no id yet must say
  `preimage=…`, never `hash=…`.

### 9.2 `headerssync` is deleted

`src/headerssync.{h,cpp}`, `src/test/headers_sync_chainwork_tests.cpp`,
`src/test/fuzz/headerssync.cpp` and the `p2p_headers_presync` fuzz target go
away, along with the PRESYNC/REDOWNLOAD state machine and its commitment
bitset.

Its premise was: *headers can be checked cheaply but must not be stored until a
chain's total work is known.* BNG has no cheap check, so PRESYNC cannot be
cheap; and BNG cannot store an unverified header at all, since an unverified
header has no name. The memory bound `headerssync` bought is now structural —
header storage is bounded by the verified chain — and the low-work-chain
defence is the pure prefilter in §8, which is strictly cheaper than PRESYNC
because it makes no second download pass.

Sync becomes one phase: `getheaders` by locator, then §7 per header.

### 9.3 BIP152 / compact blocks

R3's five required proofs are satisfied by construction:

1. Reconstruction cannot start before the digest exists, because the short-id
   SipHash key *is* the block id. The CTAM call is not an added check — it is
   the step that makes mempool matching possible at all.
2. "Already known" is a block-index hit, and index entries only exist for
   headers that were named, i.e. verified.
3. There is no `min_pow_checked` to suppress or outlive (§3.3).
4. Claimed chainwork no longer gates resource use: `CalculateClaimedHeadersWork`
   on an unnamed header is only ever an input to the §8 prefilter's
   *decline-to-work* decision.
5. There is no identity hash to accidentally compare against the target; the
   only hash a block has is the one the target check consumes.

### 9.4 P2P messages

Nothing on the wire changes shape. `inv`, `getdata`, `headers`, `block`,
`cmpctblock`, `blocktxn`, `CBlockLocator` all carry block ids, whose bytes are
now digests. `hashPrevBlock` carries the parent's digest, which makes the chain
a hash-linked chain of *proofs*: naming your parent means having witnessed its
work.

Unconnecting headers can no longer be tracked by hash (they have none). Core's
counter becomes per-peer, and the response is unchanged: send `getheaders`.

### 9.5 Mining

Simplification, not complication. `CtamMiningBackend::SolveHeader` already
returns `CtamSolvedHeader{nonce, digest}` — that digest is the new block's id,
so the miner stops computing a second hash. The template's work triple comes
from the trusted period tuple, as it does today.

### 9.6 Genesis and chainparams

`consensus.hashGenesisBlock` for every network must be re-derived: grind the
genesis nonce with CTAM against a freshly seeded zero context at the network's
initial context size (`BNG_MAJOR_WORK_CTX_SIZE_DEFAULT`, 27), using
`bitcoin-util`'s existing header-work path
([`src/bitcoin-util.cpp:130`](../../../../../src/bitcoin-util.cpp)).

The startup check that compares the genesis block's hash against the param
becomes a real CTAM round trip — one digest, once — and doubles as the node's
CTAM compatibility self-test: a daemon that computes a different genesis digest
is a daemon we must not run against (§2.3).

### 9.7 Reindex and import

`LoadExternalBlockFile` cannot key scanned blocks by their own hash. It records
file positions keyed by `hashPrevBlock` (the existing
`mapBlocksUnknownParent` mechanism, promoted from fallback to the only path)
and then walks forward from genesis, naming each block as its parent's CTAM
state becomes available. Import is therefore inherently ordered and inherently
a full CTAM replay — which it already was, for state reasons.

### 9.8 RPC

`getblock`/`getblockheader`'s `hash` field is the PoW hash. Any separate
`powhash`-style field is removed as a duplicate. Display byte order is
unchanged: the digest is a little-endian 256-bit integer
([`src/node/ctam_miner.h`](../../../../../src/node/ctam_miner.h),
`DigestMeetsTarget`), so `uint256::ToString()` reverses it exactly as Bitcoin
renders block hashes today.

### 9.9 Chainwork

Unchanged. Cumulative work is derived from the trusted energy target,
`work(expected.nBits)`. The memory dimension is an equality check, not a target
comparison, and does not weight chainwork.

---

## 10. Tests

Every nonce-grinding loop of this shape is deleted:

```cpp
while (!CheckProofOfWork(header.GetHash(), header.nBits, params)) { ++header.nNonce; }
```

It will not compile, which is the intent. Replacements, by test class:

1. **Serialization / structural tests** (`src/test/fuzz/block_header.cpp`,
   `src/test/fuzz/block.cpp`, round-trip tests): use `GetHeaderPreimageId` or
   nothing at all. They never needed a block name.
2. **Fuzz targets that need ids** (`partially_downloaded_block`, `blockfilter`,
   `utxo_snapshot`): inject ids as opaque inputs. Fuzzing must not require a
   daemon, and none of these targets is testing the digest.
3. **Unit tests that build chains** (`miner_tests`, `validation_block_tests`,
   `blockencodings_tests`, `txvalidationcache_tests`, `test/util/mining.cpp`):
   run against a shared CTAM daemon fixture, following the one-daemon-per-node
   rule already established for the functional suite
   (`test/ctam/ctam_server_bootstrap.py`).
4. **Golden vectors**: a committed set of (ancestry, header bytes) → digest
   cases, so offline builds and the fuzzers can assert digest handling —
   byte order, `uint256` conversion, target comparison — without a daemon.
   These vectors are also the cross-implementation contract against CTAM.
5. **Pure `CheckProofOfWork` unit tests** keep supplying synthetic `uint256`
   values; they test compact-target arithmetic and nothing else.

No "legacy SHA256d compatibility helper" is retained. There is nothing left for
it to be compatible with.

---

## 11. Implementation plan

Phases are ordered by compile dependency. P1 breaks the build deliberately;
P2–P6 fix it.

| # | Phase | Work | Done when |
|---|---|---|---|
| **P0** | Docs | Rewrite this file (done). Update [`doc/bng/consensus-rules.md`](../../../../consensus-rules.md) §0 and §1, [`unified-pow-check.md`](unified-pow-check.md) §2.2/§6.1, [`HasValidProofOfWork-vs-ContextualCheckBlockHeader.md`](HasValidProofOfWork-vs-ContextualCheckBlockHeader.md), [`ChangeLog.md`](ChangeLog.md) §1 and §2.2. | No doc still states the two-hash split |
| **P1** | Primitives | Delete `CBlockHeader::GetHash()` ([`src/primitives/block.h:73`](../../../../../src/primitives/block.h), [`src/primitives/block.cpp:12`](../../../../../src/primitives/block.cpp)). Add `GetHeaderPreimageId()`. Fix `CBlock::ToString()`. | Compiler emits the authoritative call-site list |
| **P2** | Naming API | `CtamPowHashResult`; `CtamMiningBackend::VerifyHeader` → `GetPowHash` returning the digest; `CtamParentAnchor`. | Verification returns a name |
| **P3** | Validation | `NamedHeader`; `AcceptBlockHeader`/`AcceptBlock`/`ProcessNewBlockHeaders` take ids; delete `min_pow_checked` everywhere ([`src/validation.h:969,1231,1239,1248,1253,1263,1274`](../../../../../src/validation.h)). Preimage→index side map in `BlockManager`. | No boolean asserts unproved work |
| **P4** | P2P | Rewrite `ProcessHeadersMessage` as §7. Add the §8 pure prefilter. cmpctblock: digest before reconstruction. Per-peer unconnecting counter. | §7 order enforced in code |
| **P5** | Delete `headerssync` | Remove `src/headerssync.{h,cpp}`, call sites, tests, fuzz targets. | Sync is one phase |
| **P6** | Storage & startup | Reindex/import ordered walk. Genesis digests per network + startup self-test + `ctam_version` gate. | Node starts on a fresh chain |
| **P7** | Mining & RPC | Use the solved digest as the id; RPC field cleanup. | No second hash on the mining path |
| **P8** | Tests | §10, all five classes. Regenerate functional-test chain caches (blocked on the regtest bech32 hrp mismatch, tracked separately). | `./run-all-tests.sh all` green |
| **P9** | Measurement | Benchmark: one digest at context size 27; a 2000-header batch; IBD projection; prefilter savings. Decide from data whether `GetBranchPeriodWorkRequirementsForHeaderBatch` survives as an optimization. | Numbers exist, recorded in `ChangeLog.md` |

**Migration.** This changes every block id, so it is a new chain: existing BNG
block files, block indexes, CTAM persisted state, test chain caches, and
hard-coded genesis/checkpoint constants are all invalidated. That is acceptable
pre-launch and is the same blast radius the CTAM 0.5.1 byte-order fix already
carried. There is no dual-mode and no migration path; nodes start from a fresh
data directory.

---

## 12. Retired risks

| Old risk | Disposition |
|---|---|
| **R1** Core's identity/work invariant is gone | **Restored.** It was the premise of every inherited path; BNG now satisfies it instead of auditing around it. §1.1 |
| **R2** `CheckHeadersAreContinuous` proves only identity linkage | **Dissolved.** `hashPrevBlock` equals the parent's digest, so continuity cannot be established without the digests. Continuity is a by-product of §7, not a cheap pre-check. |
| **R3** BIP152 inherits the broken assumption | **Closed.** All five required proofs hold by construction. §9.3 |
| **R4** `min_pow_checked` / `pow_validated_headers` are false contracts | **Deleted.** Replaced by the digest itself, which cannot be produced without the work. §3.3 |
| **R5** Headerssync counts unproved work | **Deleted with headerssync.** Work is counted only for named — hence verified — headers. §9.2 |
| **R6** Tests encode the removed Bitcoin rule | **Uncompilable.** The grinding loops cannot survive P1. §10 |

Residual items are engineering tasks with owners in §11, not open design
questions. The one genuinely unknown quantity is *cost*, and per this
repository's standing rule it is a measurement (P9), not an assertion.

---

## 13. Invariants

- A block has exactly one hash: its CTA-SHA256 digest. It is both the block id
  and the proof-of-work hash.
- There is no member function that names a block from header bytes alone.
- A header that does not connect to a block we hold has no id, is not stored,
  is not relayed, and is not misbehaviour.
- The digest is always computed with the trusted `WorkRequirements`, never with
  the header's own claims; the pure field-equality check runs first and makes
  the two the same thing on the accepted set.
- The target comparison uses `expected.nBits` and a computed digest — never a
  peer-supplied digest, and never anything a peer could have computed for free.
- `GetHeaderPreimageId()` is a local cache key. It never reaches disk, the
  wire, or a consensus map.
- SHA256d keeps every job in §5 and none outside it.
- A change to the CTA-SHA256 digest — algorithm, byte order, or replay
  segmentation semantics — is an identity change, therefore a new genesis and a
  new chain.

---

## 14. Related documents

- [`energy-vs-mem.md`](energy-vs-mem.md) — the GIP-0003 difficulty model.
- [`unified-pow-check.md`](unified-pow-check.md) — the validation argument;
  §6.1's branch-period reasoning stays valid, and §7 above explains why the
  batch prefilter it justifies is now optional rather than required.
- [`HasValidProofOfWork-vs-ContextualCheckBlockHeader.md`](HasValidProofOfWork-vs-ContextualCheckBlockHeader.md)
  — where period state, contextual validation and P2P batch checking separate.
- [`doc/bng/consensus-rules.md`](../../../../consensus-rules.md) — §1 still
  describes the retired two-hash split and is updated by P0.
- [`reorg-n-ctam-orchestration.md`](reorg-n-ctam-orchestration.md) — CTAM
  branch/trunk orchestration, unchanged by this decision.
