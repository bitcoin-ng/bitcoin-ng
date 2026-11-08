# 03 — Block identity is the proof-of-work hash

**Normative.** The `GetPowHash()` contract.

Why the previous two-hash model was withdrawn:
[`../rationale/decisions.md`](../rationale/decisions.md) §6.

A block has one hash. It is the CTA-SHA256 digest from CTAM. It is both the
block id and the proof-of-work hash. There is no second "identity" hash.

The earlier "two hashes, keep them separate" model is retired; see
[`../archive/identity-hash-vs-pow-hash.md`](../archive/identity-hash-vs-pow-hash.md).

**Code today: implemented.** `CBlockHeader::GetHash()` is gone;
`GetHeaderPreimageId()` and `HashedHeader` are what exist. `CDiskBlockIndex`
stores the id and `ConstructBlockHash()` is gone, with the §5.2 load-time
consistency checks in `BlockTreeDB::LoadBlockIndexGuts()`. headerssync and its
tests are deleted. `bitcoin_node` builds and the C++ unit suite passes; see
`broken_tests.md` for what the change broke on the way and for the two
`bitcoinkernel`-layering and assumeutxo-fixture items still open.

Sections below are kept as the rationale for what the code does, not as a
to-do list.

---

## 1. The rule

```text
block id = pow hash = CTA-SHA256(header bytes, parent's CTAM state,
                                 derived ctx size, derived minor rounds)
```

You cannot hash a header from its bytes alone. You also need its parent's CTAM
state. No parent, no hash.

---

## 2. How to compute it

Two separate steps. Do not mix them up:

- **Anchor discovery** — exact parent lookup by `hashPrevBlock`.
- **State navigation** — possibly find a common ancestor so CTAM can move to
  that parent's state.

Anchor discovery says *which* state we need. State navigation is how CTAM gets
there.

**Only anchor discovery can fail.** If we do not have the parent, there is no
state to go to, and that is the end of it.

**State navigation is logically guaranteed.**

> Every indexed parent state is reconstructible from genesis. Reconstruction may be slow or fail operationally, but not because the state is logically unreachable.

Worst case is `AdminSaveState` → `AdminReset` to zero → replay the chain → restore. That is
what `-ctamverifychain` does. It is very slow, and it costs `O(chain length)`,
but it always works. See
[`fast-forward-vs-rewind-of-ctam-overlay.md`](../analysis/ctam-overlay-reachability.md)
§4 row D and §8.7.

So never write "CTAM cannot build that state". The only question is what it
costs.

```text
parent   = LookupBlockIndex(header.hashPrevBlock)             // must exist
anchor   = (parent->nHeight, parent->GetBlockHash(), parent's ctx size)
expected = GetNextWorkRequirements(parent, &header, params)

get a CTAM overlay at `anchor`          // always possible, see §2 above
    CTAM is ahead        -> rewind to the anchor
    CTAM is on a fork    -> rewind to the common ancestor, then fast-forward
    no reachable base    -> save, reset to zero, replay              (expensive)
    ctx size changes     -> apply the transition on the overlay
hash the header on that overlay, using `expected`
read the digest
release the overlay
return the digest
```

Rules — all must be true:

- **Take the height from the parent, not the header.** Use
  `parent->nHeight`. Never use `header.nHeight - 1`. `header.nHeight` is a
  number the peer picked ([`block.h:57`](../../../../../src/primitives/block.h)).
  We only check it (`nHeight == parent->nHeight + 1`). We never use it.
- **`hashPrevBlock` is the whole anchor.** It points at the parent. The parent
  points at its parent. So it pins the whole chain back to genesis. Height adds
  nothing.
- **Use `expected` for the CTAM call, not the header's own fields.** The
  header's `nBits`, `nMajorWorkCtxSize` and `nMinorWorkRounds` are peer claims.
  `CheckHeaderProofOfWork` ([`pow.h:113`](../../../../../src/pow.h)) checks the
  claims against `expected` first, before any CTAM call.
- **Genesis** (`hashPrevBlock` is null) hashes against B_0, the seed blob. The
  CTAM server derives it at startup, and the node checks the result against
  `hashGenesisBlock` in the handshake, which also proves the server is the right one.
- **Do not cache the digest inside `CBlockHeader`.** No `m_hash` field, no lazy
  memo on the struct: the digest is only meaningful against a parent, and the
  struct does not carry one. A computed block id may still be stored in
  `CBlockIndex` (`phashBlock`), serialized with the index (§5.2), or carried
  along the validation pipeline (`HashedHeader`, §5.1). Keeping parent overlays
  around for speed is fine too.
- **A trunk match may seed the overlay.** It is not proof the candidate is
  valid.
- **No fallback.** No SHA256d fallback. No zero-hash. No "compute later". If a
  CTAM call fails, that is a typed CTAM error, never a made-up value.

### 2.1 The signature must be able to fail

`uint256 GetHash() const` cannot work. Hashing can fail for reasons that are
not the header's fault, and a `uint256` has nowhere to say so.

| Result | Meaning | Peer |
|---|---|---|
| `VALID` | digest computed, met `target(expected.nBits)` | accept |
| `INVALID_HEADER` | digest computed, missed the target | punish |
| `BRANCH_STATE_MISMATCH` | **we cannot tell** — the cheap path did not line up | do not punish |
| `TRUNK_MOVED` / `BACKEND_UNAVAILABLE` | our problem | do not punish |

`BRANCH_STATE_MISMATCH` does **not** mean the state is unreachable. Nothing is
unreachable (§2). It means the cheap path did not work this time. Retry, or pay
for the expensive path. Either way we did not learn anything about the header,
so we say "cannot tell".

Never treat "cannot tell" as "invalid". If we do, an attacker can feed us
headers we cannot anchor and get honest peers banned.

### 2.2 What produces `TRUNK_MOVED`, and why `cs_main` does not prevent it

Half of the invariant is real: hashing only ever creates and deletes disposable
branches. It never commits, so it cannot move the trunk itself
([`ctam_miner.cpp:432`](../../../../../src/node/ctam_miner.cpp)).

The other half — "the caller holds `cs_main`, so trunk-changing operations
cannot run concurrently" — does not hold here. The trunk is *daemon* state, not
process state, and every trunk-mutating entry point in the node is declared
`LOCKS_EXCLUDED(cs_main)` ([`ctam_sync.h:36,53,64,69,75`](../../../../../src/node/ctam_sync.h)).
The validation-interface worker that commits on connect and repairs on
disconnect runs *without* `cs_main`, by design
([`ctam_sync.cpp:498`](../../../../../src/node/ctam_sync.cpp)). Holding
`cs_main` while hashing excludes nothing on the CTAM side.

What does serialize is `GetCtamVerificationGenerationMutex()`, held for the
whole verification call. Verification deliberately does **not** take
`GetCtamTrunkMutex()`, because that mutex covers long blocking REST sequences
and we are under `cs_main`. Three producers survive that:

| Producer | Concurrent? | CTAM problem code |
|---|---|---|
| `RepairActiveTip`, `RewindDisconnectedBlock`, `CommitReorgPivot`, `EnsureAlignedTo`, `EnsureProducerReady` move the trunk mid-call. Each takes only the trunk mutex; verification holds only the generation mutex, so the lock sets are disjoint. The `expect_height`/`expect_block_hash` pair on `POST /branches` turns this into a typed 409 instead of a wrong digest | yes | `tip-mismatch` |
| A retained parent branch from an earlier call was orphaned by a commit in between, or the daemon restarted and cleared its branch registry. Retained keys live in a process-global map spanning calls ([`ctam_miner.cpp:98`](../../../../../src/node/ctam_miner.cpp)), so the staleness surfaces on the *next* call, not the one that caused it | **no** | `branch-orphaned`, `branch-not-found` |
| Another client on the same endpoint commits — a second node, an operator's `curl`, a test sharing one daemon. `cs_main` is a process lock | yes, outside our process | any of the three |

`CommitConnectedBlock`'s steady-state path and the miner's winner commit are
*not* on that list. Both cross `cs_main` and then take the generation mutex
before committing ([`ctam_sync.cpp:234`](../../../../../src/node/ctam_sync.cpp),
[`ctam_miner.cpp:335`](../../../../../src/node/ctam_miner.cpp)), so neither can
land inside one hash call. That is what keeps an ordered header batch's
retained lineage alive between two headers.

`VerifyHeader` already absorbs the common case: on the first `TRUNK_MOVED` it
drops every retained key and retries once from a fresh status
([`ctam_miner.cpp:404`](../../../../../src/node/ctam_miner.cpp)). Only a second
mismatch reaches validation, which is why the row reads "our problem" rather
than "retry".

New API, from the shape we already have
([`ctam_miner.h:152`](../../../../../src/node/ctam_miner.h)):

```cpp
CtamPowHashResult GetPowHash(const CBlockHeader& header,
                             const WorkRequirements& expected,
                             const CtamParentAnchor& parent,
                             const Consensus::Params& params);
```

No zero-argument version. Deleting `CBlockHeader::GetHash()` makes the compiler
list every site that assumed a free hash. §3 sorts that list.

---

## 3. When may you hash a header?

**Anchored** = `LookupBlockIndex(header.hashPrevBlock)` finds a parent.

That is the whole test. Do not add "…and CTAM can reach its state". CTAM can
always reach it (§2).

**Hash-ready** = anchored, *and* its work fields match the `WorkRequirements`
derived from that parent.

Only hash a hash-ready header.

### 3.1 No parent — stop until the ancestry is known

**The block has no parent in our index. Stop until the ancestry is known.**

Drop the bytes. Send `getheaders`. Do not punish the peer. It is not
misbehaviour — it usually just means they are ahead of us.

An unanchored header has no id, so there is nothing to work with:

- do not store it
- do not relay it
- do not use it as a map key
- do not use it as a parent link for anything else

This is the normal case during sync, not an error. Once the peer sends us the
missing chain, the header comes back and this time it has a parent.

Do **not** cache it as a rejection. The step-1 cache holds *rejections*, and
"no parent yet" is not a rejection. Cache it and the header gets ignored when
the parent finally shows up.

### 3.2 Forks are fine

You do not need a special check for "shares an ancestor with the tip". Every
block in `m_block_index` came from genesis, so an anchored header always shares
one. Rewind-to-common-ancestor is just how CTAM gets to the anchor.

So: a fork header whose parent we hold is as hashable as one on the tip. What
we cannot hash is a header whose parent we do not hold. Its claimed height does
not matter.

### 3.3 Hash-ready does not mean valid

- It does not mean the block connects, or its transactions are good, or it is
  on the best chain.
- Hash-readiness does not travel. It holds for (header, parent index entry,
  tuple) at the moment of the call. Put the header in a message, a blk file or
  an RPC argument and it comes back not hash-ready.
- Hashing a header that is not hash-ready does not give a slightly-off answer. It gives a
  number that is not the block's id on any chain. That is worse than an error,
  because it looks like a real id and will index and relay like one.

---

## 4. Every place `GetHash()` is called today

Four groups. Most call sites do not need to *compute* a hash. They need to
*know* one.

### Group R — read an id we already have

Take it from `CBlockIndex::GetBlockHash()` (just reads `phashBlock`, free), the
`inv`/message that carried the block, a map key, or a parameter.

| Site | Where the id comes from |
|---|---|
| [`validation.cpp:2449`](../../../../../src/validation.cpp) `ConnectBlock` | `pindex->GetBlockHash()`. The call only feeds an assert against `phashBlock`, so drop the assert |
| [`validation.cpp:3545`](../../../../../src/validation.cpp) `ActivateBestChain` | compare with `pindexMostWork->GetBlockHash()` |
| [`net_processing.cpp:2010,2095,2286,2351,2495,3381,3384,4628,4646,4718,4727,4732`](../../../../../src/net_processing.cpp) | the `inv`, the `CBlockIndex`, or `mapBlockSource`'s key |
| [`validationinterface.cpp:217,237,252,257`](../../../../../src/validationinterface.cpp) | block is already accepted; read the index |
| [`index/txindex.cpp:101`](../../../../../src/index/txindex.cpp) | the `CBlockIndex` being indexed |
| [`node/blockstorage.cpp:222,1029`](../../../../../src/node/blockstorage.cpp) | passed in by the caller |
| [`node/ctam_sync.cpp:70`](../../../../../src/node/ctam_sync.cpp), [`ctam_miner.cpp:359`](../../../../../src/node/ctam_miner.cpp) | the solved digest, or the index entry |
| [`rpc/mining.cpp:225,452,1103,1146`](../../../../../src/rpc/mining.cpp), [`rpc/blockchain.cpp`](../../../../../src/rpc/blockchain.cpp) | the id returned by submission, or the index |
| [`node/interfaces.cpp:317`](../../../../../src/node/interfaces.cpp), [`signet.cpp:127`](../../../../../src/signet.cpp), [`validation.cpp:5414`](../../../../../src/validation.cpp) | `consensus.hashGenesisBlock`. Compare with it; never recompute it |

### Group N — really compute, on an anchor (full list)

| # | Site | Anchor |
|---|---|---|
| 1 | `HEADERS`, one header at a time, in order ([`net_processing.cpp:2584`](../../../../../src/net_processing.cpp)) | the known parent, then each header just indexed |
| 2 | `cmpctblock` header, before rebuilding ([`net_processing.cpp:4416`](../../../../../src/net_processing.cpp), [`blockencodings.cpp:191`](../../../../../src/blockencodings.cpp)) | the announced parent |
| 3 | `AcceptBlockHeader` ([`validation.cpp:4431`](../../../../../src/validation.cpp)) | the parent — but see §5.1 |
| 4 | a `block` message whose header we never accepted (rare) | the known parent |
| 5 | `TestBlockValidity` ([`validation.cpp:4757`](../../../../../src/validation.cpp)), for `getblocktemplate` proposals | `tip` |
| 6 | `submitblock` / `generateblock` ([`rpc/mining.cpp:792`](../../../../../src/rpc/mining.cpp)) | the tip's branch |
| 7 | our own miner — the digest comes back from the solve ([`ctam_miner.cpp`](../../../../../src/node/ctam_miner.cpp)), no extra call | the tip it mined on |
| 8 | genesis check at startup ([`chainparams.cpp:198,297,394,524,641`](../../../../../src/kernel/chainparams.cpp)) | CTAM zero state |
| 9 | reindex / `loadblock`, in chain order ([`validation.cpp:5484,5576`](../../../../../src/validation.cpp)) | the block replayed just before — see §5.3 |

1–6 and 9 can be driven by an attacker. 8 runs once.

### Group P — preimage id, never a block id

For local caches only: seen-header dedupe, rejected-header cache, log lines for
headers with no id yet.

```cpp
// src/primitives/block.h — NOT a block id.
//! SHA256d over the header bytes. Identifies the bytes we would hand CTAM, not
//! the block they would become. Local caches only. Never on disk, never on the
//! wire, never a consensus map key.
uint256 GetHeaderPreimageId(const CBlockHeader& header);
```

This is the only new use of SHA256d on a header. It lets us skip repeat headers
before spending CTAM work (§7 step 1). Not a member function. Not called
`hash`. [`CBlock::ToString()`](../../../../../src/primitives/block.cpp) prints
`preimage=…`, never `hash=…`.

### Group F — cannot stay as they are

Listed one by one in §5.

---

## 5. Sites that must change

### 5.1 `AcceptBlockHeader`'s duplicate check

[`validation.cpp:4431`](../../../../../src/validation.cpp):

```cpp
uint256 hash = block.GetHash();
BlockMap::iterator miSelf{m_blockman.m_block_index.find(hash)};
```

In Core this is free and runs first. Here it would cost a CTAM round trip just
to build the key for a lookup meant to *avoid* work.

Fix: answer "already known?" from the preimage→index side map (§5.2), no digest
needed. Then `AcceptBlockHeader` takes a header that already has its id —
`HashedHeader{header, pow_hash}` — instead of computing one itself. Hashing
moves up into the pipeline (§7), where it happens once per header.

### 5.2 `CDiskBlockIndex::ConstructBlockHash()`

[`chain.h:455`](../../../../../src/chain.h). `LoadBlockIndexDB` gets every
entry's id by re-hashing it
([`blockstorage.cpp:125`](../../../../../src/node/blockstorage.cpp)):

```cpp
CBlockIndex* pindexNew = insertBlockIndex(diskindex.ConstructBlockHash());
```

With a CTAM hash this is a full replay of the whole index at every startup. And
leveldb hands entries back in key order, not chain order, so it cannot be done
at all.

Fix: **store the id.** `CDiskBlockIndex` gets the 32-byte digest as a
serialized field. Delete `ConstructBlockHash()`.

Two knock-ons. The on-disk index format changes — fine, §8 makes this a new
chain anyway. And the index db is now trusted rather than re-checked — same as
`blk*.dat`, which we already trust.

`src/test/fuzz/chain.cpp:26` calls `ConstructBlockHash()` and goes too.

#### Startup consistency checks

Storing the id removes the only thing that used to *derive* it, so a corrupt or
foreign entry now propagates silently. Recomputing the digest is what we just
ruled out, but a stored id still has to agree with everything stored beside it.
Check the cheap agreements at load, before the entry joins `m_block_index`:

| Check | Catches |
|---|---|
| Stored id == the leveldb key it was read under | a mismatched or rewritten record |
| `hashPrevBlock` resolves to a loaded entry (or is null exactly at genesis) | a truncated, partially written, or spliced index |
| `nHeight == pprev->nHeight + 1`; genesis is the only height 0 | a grafted or renumbered entry |
| Genesis's stored id == `consensus.hashGenesisBlock` | an index built for another network, or before a digest change (§8) |
| An index-format version field, written at creation and refused if unknown | a format from before the stored-id change, read as if it were current |

All of it is `O(entries)` in memory, no digests and no CTAM calls, and it needs
no new pass. Loading is already two passes: `LoadBlockIndexGuts` links `pprev`
as it reads ([`blockstorage.cpp:125`](../../../../../src/node/blockstorage.cpp)),
then a height-sorted walk computes the derived fields
([`blockstorage.cpp:443`](../../../../../src/node/blockstorage.cpp)). The key
and version checks belong in the first, the link, height and genesis checks in
the second — which visits parents before children, so `pprev` is already
checked when a child is reached.

This is integrity, not proof. It cannot tell us the stored id is the digest
CTAM would produce — only that nothing in the index contradicts it. A failure
means "this datadir is not usable as it stands", so it should ask for a
reindex, not fail a block. `-ctamverifychain` remains the only thing that
actually re-proves the ids ([`validation.cpp:4950`](../../../../../src/validation.cpp)),
and it stays opt-in because it costs a full replay.

### 5.3 `LoadExternalBlockFile`

[`validation.cpp:5484`](../../../../../src/validation.cpp):

```cpp
CBlockHeader header;
blkdat >> header;
const uint256 hash{header.GetHash()};
```

Blocks sit in a blk file in the order they arrived, not chain order. Hashing
one on sight is the forbidden call.

Fix: the existing `mapBlocksUnknownParent` path becomes the only path. Store
file positions keyed by `hashPrevBlock`. Then walk forward from genesis and
hash each block once its parent's CTAM state is ready. The recursive loop at
[`validation.cpp:5576`](../../../../../src/validation.cpp) already works this
way. Import becomes ordered and becomes a full CTAM replay — which it already
was, for state reasons.

### 5.4 `CMerkleBlock` — `gettxoutproof`, `importprunedfunds`

[`txoutproof.cpp:161`](../../../../../src/rpc/txoutproof.cpp) and
[`backup.cpp:71,84`](../../../../../src/wallet/rpc/backup.cpp):

```cpp
LookupBlockIndex(merkleBlock.header.GetHash())
```

A `CMerkleBlock` is a hex blob the user pastes in
([`merkleblock.h:130`](../../../../../src/merkleblock.h)). It carries a bare
header, so it is never anchored. And we hash it *in order to look it up*, which
is circular.

Fix: look up the parent by `header.hashPrevBlock`, then **find the indexed
child whose complete serialized header matches the supplied header.**

A parent may have several children — that is what a fork is — so "the child of
that parent" does not identify a block. The full serialized header does: two
indexed entries with identical header bytes would be the same block. Match on
every field, not on `hashMerkleRoot` or a prefix.

- Exactly one match → that entry is the block. Return it.
- No match → we do not have that block. Reject; do not fall back to the child
  on the active chain.
- The candidate set is the indexed entries whose `pprev` is that parent. On the
  active chain that is `ActiveChain()[parent->nHeight + 1]` directly; off it,
  Core keeps no parent→children index, so it is a scan
  ([`GetAllBlockIndices()`](../../../../../src/node/blockstorage.h), a
  `cs_main` walk). `gettxoutproof`/`importprunedfunds` are low-rate user RPCs,
  so the scan is acceptable — but measure before assuming the active-chain
  shortcut covers enough calls to matter.

Wire format unchanged. No digest spent.

### 5.5 Header continuity and low-work chains

`CheckHeadersAreContinuous`
([`net_processing.cpp:2584`](../../../../../src/net_processing.cpp)) walks
`hashLastBlock = header.GetHash()` to prove linkage cheaply. There is no cheap
linkage proof now: `hashPrevBlock` holds the parent's *digest*. Linkage falls
out of hashing each header (§7 step 6). It is no longer a pre-check.

`headerssync` (`src/headerssync.cpp:149,264,276,307` — **the file is deleted**; this refers to the pre-change tree)
loses its reason to exist. PRESYNC means "check cheaply without storing", and
there is no cheap check.

Replace it with a pure prefilter that spends no digests. Treat the batch as a
tentative run in order. Get heights from the known parent. Work out the
difficulty schedule from timestamps and heights. Check each header's three
fields against it. Add up the claimed work. If the batch cannot beat our tip's
`nChainWork`, do not follow it.

The prefilter only ever *declines to work*. It never accepts and never
punishes. That is why guessing the linkage is safe here. Skip it on
`fPowAllowMinDifficultyBlocks` networks. See
[`only-partial-anti-DoS.md`](07-p2p-headers.md) and
[`presync.md`](../analysis/presync.md).

### 5.6 Tests and fuzz

Every loop like this stops compiling. That is the point:

```cpp
while (!CheckProofOfWork(header.GetHash(), header.nBits, params)) { ++header.nNonce; }
```

([`test/util/mining.cpp:68`](../../../../../src/test/util/mining.cpp),
[`blockencodings_tests.cpp:54,285`](../../../../../src/test/blockencodings_tests.cpp),
`src/test/headers_sync_chainwork_tests.cpp:31` (deleted),
`src/test/fuzz/p2p_headers_presync.cpp:148` (deleted).)

- **Serialization tests** ([`fuzz/block.cpp:53`](../../../../../src/test/fuzz/block.cpp),
  [`fuzz/block_header.cpp:25,36,39`](../../../../../src/test/fuzz/block_header.cpp),
  [`bng/header_tests.cpp:90`](../../../../../src/test/bng/header_tests.cpp)):
  use `GetHeaderPreimageId`, or nothing. They never needed a block id.
- **Fuzz targets that need ids** (`partially_downloaded_block`, `blockfilter`,
  `utxo_snapshot`, `block_index`): pass ids in as opaque bytes. Fuzzing must
  not need a daemon, and none of these tests the digest.
- **Tests that build chains** (`miner_tests`, `validation_block_tests`,
  `blockencodings_tests`, `txvalidationcache_tests`, `blockfilter_index_tests`,
  `test/util/mining.cpp`): use a shared CTAM daemon fixture, one daemon per
  node (`test/ctam/ctam_server_bootstrap.py`).
- **Golden vectors**: committed `(ancestry, header bytes) -> digest` cases.
  Lets offline builds check byte order, `uint256` conversion and the target
  comparison with no daemon. Also our contract against CTAM.
- `merkleblock_tests` / `bloom_tests` compare `merkleBlock.header.GetHash()`
  with `block.GetHash()`. Both sides become the fixture's known id.

Keep no SHA256d compatibility helper. Nothing is left to be compatible with.

---

## 6. Where SHA256d stays

CTA-SHA256 replaces SHA256d for **block headers only**. Everywhere else SHA256d
stays exactly as it is:

1. **Transaction ids** — `CTransaction::GetHash()` (txid), `GetWitnessHash()`
   (wtxid). Mempool keys, `inv`, `getdata`, orphan maps, `SaltedTxidHasher`,
   fee estimation, wallet.
2. **Merkle roots** — `BlockMerkleRoot`, `BlockWitnessMerkleRoot`
   ([`consensus/merkle.cpp`](../../../../../src/consensus/merkle.cpp)), and the
   segwit commitment in the coinbase. Built over txids. Never touches CTAM.
3. **Merkle proofs** — `CMerkleBlock`, `CPartialMerkleTree`, `gettxoutproof`.
   Internal hashing is SHA256d. The block itself is identified by its block id
   (§5.4).
4. **`hashHistoryMMRRoot`** — reserved, always null today
   ([`node/miner.cpp:179`](../../../../../src/node/miner.cpp)). When built: its
   **leaves are block ids**, its internal nodes are SHA256d.
5. **BIP157/158 filters** — the filter hash and the filter header chain are
   SHA256d ([`blockfilter.cpp`](../../../../../src/blockfilter.cpp)). Filters
   are *keyed* by block id.
6. **BIP152 short ids** — SipHash-2-4, keyed from the block id and the nonce
   ([`blockencodings.cpp`](../../../../../src/blockencodings.cpp)). The
   function is unchanged. The key is now a digest, which is why we must hash
   the header before rebuilding a compact block (§4, Group N #2).
7. **P2P framing** — message checksums, `CNetMessage` hashing, handshake.
8. **Scripts, signatures, addresses** — `Hash160`, script hashes,
   `SignatureHash`, BIP340/341 tagged hashes, HD derivation, descriptor
   checksums, `CDBWrapper` obfuscation keys, `SaltedOutpointHasher`.
9. **File checksums** — undo and block files
   ([`blockstorage.cpp:974`](../../../../../src/node/blockstorage.cpp)).
10. **Signet signing** — SHA256d over the modified header serialization
    ([`signet.cpp`](../../../../../src/signet.cpp)).
11. **The header preimage id** (§4, Group P) — the one new use, local only.

---

## 7. Header arrival, in order

Steps 1–4 are free. Step 5 is the only one that costs CTAM work.

```text
1. Seen it before?   GetHeaderPreimageId(header) in the seen/rejected cache?
                     yes -> reuse the cached id or the cached rejection. Stop.

2. Find the parent   parent = LookupBlockIndex(header.hashPrevBlock)
                     not found -> no id, cannot store. Drop it, send getheaders.
                     NOT misbehaviour. Stop.

3. Derive the tuple  expected = GetNextWorkRequirements(parent, &header, params)

4. Free checks       CheckHeaderProofOfWork(header, expected, params)
                     + nHeight == parent->nHeight + 1, timestamp/MTP, version
                     mismatch -> invalid. Punish. Cache the rejection. Stop.
                     No CTAM call was made.

5. Hash it           GetPowHash(header, expected, anchor(parent), params)
                     VALID                 -> id = result.pow_hash
                     INVALID_HEADER        -> invalid, punish
                     BRANCH_STATE_MISMATCH -> cannot tell, no punish, retry later
                     TRUNK_MOVED / BACKEND_UNAVAILABLE -> fail closed, no punish

6. Index it          AcceptBlockHeader({header, id}) under key = id
                     the next header in the batch now has an indexed parent,
                     so step 2 works for it and step 3 is exact.
```

Two things follow:

- **The parent is always there.** Step 6 indexes each header before we start
  the next one. So step 3 never has to guess a tuple.
  `GetBranchPeriodWorkRequirementsForHeaderBatch`
  ([`pow.h:72`](../../../../../src/pow.h)) is still correct but no longer
  needed — it existed to get a tuple *without* the parent. Keep it only if a
  measurement shows it pays.
- **One bad peer costs us one digest per batch.** The batch stops at the first
  failure. Step 4 is free. A header that reaches step 5 and misses the target
  is definitely bad, because we set that target ourselves. Honest peers cost
  one digest per accepted header, which we owe anyway. Repeat headers cost
  nothing. How long one digest takes is a measurement, not a claim.

---

## 8. Invariants

- A block has one hash: its CTA-SHA256 digest. Block id and PoW hash are the
  same 32 bytes.
- No member function gets a block's id from header bytes alone.
- The anchor is `hashPrevBlock` and the parent it points at. `header.nHeight` is
  checked, never used, and never sizes anything.
- Always hash with the `WorkRequirements` we derived ourselves. The free field
  check runs first, which is what makes the header's own claims equal to them.
- Only hash-ready headers get hashed. Hash-ready is not valid.
- A header that does not connect to a block we hold has no id, is not stored,
  is not relayed, and is not misbehaviour.
- "Cannot tell" is never "invalid". Only a missed target against a tuple we set
  ourselves is punishable.
- Store the id. Never rebuild it at load.
- SHA256d keeps every job in §6 and none outside it. `GetHeaderPreimageId()`
  never reaches disk, the wire, or a consensus map.
- Changing the digest — algorithm, byte order, replay segmentation — changes
  every block id. That means a new genesis and a new chain. Old block files,
  indexes, CTAM state, test chain caches and genesis constants all become
  invalid. No dual mode. No migration.

---

## 9. Related docs

- [`energy-vs-mem.md`](00-two-dials.md) — the GIP-0003 difficulty model.
- [`unified-pow-check.md`](02-work-requirements.md) — §6.1 still holds; §7 above
  says why its batch prefilter is now optional.
- [`add-block-height-into-header.md`](04-header-format.md) §2.2,
  §5.2b, §5.4 — what may read `nHeight`.
- [`fast-forward-vs-rewind-of-ctam-overlay.md`](../analysis/ctam-overlay-reachability.md),
  [`reorg-n-ctam-orchestration.md`](../architecture/12-orchestration.md) — how the
  overlay gets to an anchor.
- [`only-partial-anti-DoS.md`](07-p2p-headers.md),
  [`presync.md`](../analysis/presync.md) — the prefilter that replaces PRESYNC.
- [`idenity-hash-vs-pow-hash.md`](03-block-identity.md) — retired.
