# 08 — Genesis is height 0; the initial trunk state S0 has no height

Two facts, and one thing that follows from holding both:

1. **Genesis is a block at height 0.** It is mined, it is CTA-hashed through the CTAM server, and it
   is committed to the trunk like every other block.
2. **The initial trunk state has no height.** The field is *absent*, not zero — height counts
   blocks, and no block is in it yet. Both type systems say so: `Option<BngTrunkMetadata>` in CTAM
   (`ctam/src/state/machine.rs`) and `std::optional<uint64_t> bng_height` in
   [`ctam_client.h`](../../../../../src/crypto/ctam_client.h).

So **height 0 and "no height" are different states, and nothing may substitute one for the other.**
The initial state is **S0**; genesis's state is **S1**. They are one commit apart, and that commit
is genesis's own.

---

## 1. The model

### 1.1 Three states, three names

| # | State | Height | What it is |
|---|---|---|---|
| **S0** | **Initial trunk state**, informally *pre-genesis* | **none** — `None` / `nullopt` | A fresh trunk at the floor context size, seeded from the resize seed blob. No block has been hashed into it: the committed block is null and the checkpoint metadata is void. |
| **S1** | **Genesis's state** | 0 | S0 with genesis's CTA-SHA256 writes applied, committed at `(0, hashGenesisBlock)`. |
| **S2** | **Block 1's state** | 1 | S1 with block 1's writes applied. |

S0 → S1 is a state transition produced by hashing a block, identical in kind to S1 → S2. Asking for
S0's height is a category error, which is why the field is an `Option`.

### 1.2 The two hashes, and what each answers

`GET /status` reports two 32-byte identities. They answer different questions, and conflating them
is the modern form of the height mistake:

| Field | Question | Moves? | Can BNG compute it? |
|---|---|---|---|
| `network_s0_hash` | **Which network is this server on?** | Never — invariant across resize, commit, reset and restart | **Yes.** `ComputeCtamS0()` ([`ctam_trunk_identity.h`](../../../../../src/crypto/ctam_trunk_identity.h)), from chain parameters alone, before any connection exists |
| `trunk_hash` | **Where is this server's trunk?** | On every commit, checkpointed or not | Only at a freshly reset floor-sized trunk, where the reset origin coincides with S0 |

```
network_s0_hash = TaggedHash("BNG/CTAM/TrunkS0/1",
                             CTAM_S0_FLOOR_CONTEXT_SIZE:u64le
                             ‖ resize_seed_blob_sha256[32] ‖ init_b0_with_random_blob_seed:u8)
```

**The floor context size is pinned, not read live.** GIP-0003 retargets the memory dial, so a value
derived from the live `context_size` would follow chain state: the handshake would pass at startup
and begin failing at the first memory retarget between two correctly configured peers.
[`10-ctam-server-handshake.md`](10-ctam-server-handshake.md) owns that contract; this document only
consumes it.

The two predicates are correspondingly different, and both live in
[`ctam_sync.h`](../../../../../src/node/ctam_sync.h):

- `CtamIsAtInitialState(status, params)` — **position.** `trunk_hash == network_s0_hash`, both read
  off one response with nothing recomputed. It never *infers* the answer from height. It does
  *assert* that `bng_height` and `bng_block_hash` are absent, and the direction is the whole point:
  the identity is established first, by the hash, and absent metadata is then an invariant *given*
  S0 rather than evidence *for* it. A response carrying both is self-contradictory, and refusing it
  is fail-closed.
- `CheckCtamNetworkIdentity(status, params)` — **network.** `network_s0_hash` against
  `ComputeCtamS0()` from chainparams. Nothing on the local side is read from the server, which is
  what makes it an identity rather than an echo. Checked once at startup
  ([`init.cpp`](../../../../../src/init.cpp)) and in `ResetCtamStateForTest()`, which is the unit
  suite's stand-in for it; a mismatch is fatal and never retried.

Two limits, so nothing quietly depends on a stronger reading:

- **`trunk_hash == network_s0_hash` means "the trunk is at S0", not "nothing was ever committed".**
  A reset at the floor size reproduces S0 byte-identically, and since CTAM 0.7.2 so does a rewind
  that unwinds the whole journal (§5). A node that reset away real history, one that popped back to
  S0, and a fresh one are indistinguishable. Harmless — the states really are equal — but the
  predicate answers a question about *state*, never about *history*.
- **S1 and beyond are not computable by BNG.** They cover the branch overlays committed, which only
  a server that replayed the same blocks has. BNG caches and compares those and must not name rewind
  targets by hash. **Rewind lineage is `(height, block_hash)` and stays that way.**

### 1.3 What S0 does not cover: the live context size

`network_s0_hash` pins the *floor* size, so `CtamIsAtInitialState()` says nothing about the size the
trunk currently holds. "At the initial state" and "at the size this work is defined for" are two
questions, and a path needing both must ask both. `GetGenesisPowHash`'s `canonical_zero` does
exactly that ([`ctam_miner.cpp`](../../../../../src/node/ctam_miner.cpp)); that second term is
load-bearing, not redundant.

### 1.4 The CTAM server's view: heights are origin-free

**CTAM has no genesis block.** No genesis constant, no height-0 special case, no chain validation.
`bng_height: u64` is opaque data BNG hands to `POST /branches/{key}/commit`; the engine only checks
that the heights and hashes it was told chain together — no `> 0` check, no monotonicity check, no
"must be parent + 1" (`ctam/src/server/rest/branches.rs`). Height 0 is a first-class value on disk:
`prev_height` is `Option<u64>` (a bincode tag byte, not the value 0), and the live trunk's "no
checkpoint" sentinel is `u64::MAX`.

The single bridge between BNG heights and CTAM's journal is a *difference*,
`steps = tip_height - back_to_height` (`machine.rs`), so the origin cancels; the rewind then walks
`.iter().rev().take(steps)`, where `steps` is a cardinality and not an offset. **CTAM is neither
0-based nor 1-based — it is origin-free by construction**, and committing genesis at height 0
required no CTAM change at all. Every "genesis boundary" in this system is a BNG convention
projected onto a server that does not have one.

Two consequences BNG must honour:

- **BNG must commit dense, consecutive heights.** `steps = tip_height - back_to_height` bakes in
  *one commit == exactly +1 height*, and nothing enforces it. Commit heights 1, 2, 5 and then rewind
  5 → 2: `steps` computes 3 while only 2 entries separate them, the walk runs off the bottom of the
  stack, and the answer is `HistoryMismatch`. The pair-matching itself would be fine; it is the
  count *derived by arithmetic* that breaks. This is unstated on CTAM's side and should be
  documented or enforced there. The one target where the arithmetic does not apply is S0 (§5):
  there the count is the whole retained journal, not a height difference, because there is no
  height to subtract.
- **A commit without checkpoint metadata clears the whole retention stack** (`machine.rs`), so
  rewind history is not merely bounded by `rewind_history_depth` (288) — it is destroyed outright by
  any unlabelled commit. Callers plan against `rewind_usable_depth`, never against `rewind_depth`.

---

## 2. Genesis is at height 0

Settled, consistent across the codebase, and not up for debate. Height counts **ancestors**; genesis
has none, so it is 0.

| Where | Code | Says |
|---|---|---|
| Block index default | `int nHeight{0};` ([`chain.h`](../../../../../src/chain.h)) | an index with no parent is 0 |
| Index assignment | the `+1` rule runs only when a parent lookup succeeded ([`blockstorage.cpp`](../../../../../src/node/blockstorage.cpp)) | genesis's null `hashPrevBlock` misses, so the initializer stands |
| Index consistency check | `pindex->pprev == nullptr \|\| pindex->nHeight != pindex->pprev->nHeight + 1` ([`blockstorage.cpp`](../../../../../src/node/blockstorage.cpp)) | a null-parent index is exempt from `+1` |
| Header field | `//! Absolute height this block *claims* to be at; genesis is 0.` ([`block.h`](../../../../../src/primitives/block.h)) | stated outright |
| Enforcement | `GetGenesisPowHash` throws unless `genesis.nHeight == 0` ([`ctam_miner.cpp:245`](../../../../../src/node/ctam_miner.cpp)) | checked at runtime |

`CBlockIndex::nHeight` and `CBlockHeader::nHeight` therefore agree on genesis, as
[`06-header-validation.md`](06-header-validation.md) requires of every block.

**Renumbering genesis to height 1 is not on the table.** It would touch `getblockhash(0)`,
`GetAncestor(0)`, halving arithmetic, prune boundaries, assumeutxo heights and BIP9 windows, and buy
nothing: the distinction that matters is absent-versus-zero, which survives any renumbering.

### 2.1 Open: nothing *sets* it

[`CreateBNGGenesisBlock`](../../../../../src/kernel/chainparams.cpp) sets every other consensus field
explicitly — `nMajorWorkCtxSize` and `nMinorWorkRounds` among them — and never touches `nHeight`.
Genesis inherits `0` from `SetNull()` ([`block.h`](../../../../../src/primitives/block.h)), so the
invariant holds by default-initialization and is asserted in a different translation unit. It should
be set where the other fields are set.

---

## 3. Genesis is an ordinary block: it is mined, and it is CTA-hashed

Nothing about genesis's header is special. Every field is either a normal mined value or the trivial
consequence of having no parent:

| Field | Genesis (mainnet) | Special? |
|---|---|---|
| `nVersion` | 1 | no |
| `hashPrevBlock` | null | only because nothing precedes it |
| `hashMerkleRoot` | `BlockMerkleRoot(genesis)` | no — computed normally |
| `hashHistoryMMRRoot` | null | empty history, same reason |
| `nTime` | 1769169600 | no |
| `nBits` | `0x1f00ffff` | ordinary starting energy target |
| `nMajorWorkCtxSize` | `BNG_MAJOR_WORK_CTX_SIZE_DEFAULT` | ordinary starting memory dial |
| `nMinorWorkRounds` | `BNG_MINOR_WORK_ROUNDS_FIXED` | the consensus constant every block carries |
| `nHeight` | 0 | first block |
| `nNonce` | 67016 | **searched for — genesis carries real work** |

([`chainparams.cpp:91-127, 210`](../../../../../src/kernel/chainparams.cpp); testnet's nonce is
105906 at `:321`)

Its proof is produced by the same two calls every other header gets —
`BuildCtamHeaderMiningWork(genesis)`, then the CTA-SHA256 message. No special-cased digest, no
sentinel, no second hash function. **Genesis is mined by CTA-SHA256 through the CTAM server, like
every other BNG block.**

### 3.1 Where the folklore comes from

Regtest genesis has `nNonce = 0` ([`chainparams.cpp:701`](../../../../../src/kernel/chainparams.cpp),
`nBits = 0x207fffff`). It is mined — it simply succeeded on the first attempt under a max-easy
target. Anyone reading only the regtest line concludes genesis is unmined. It is not.

### 3.2 Genesis's proof is not re-derived on the header path

Recorded because it is easy to mistake for evidence that genesis has no proof. It has one; the node
just does not re-derive it per header. [`validation.cpp:4490`](../../../../../src/validation.cpp)
short-circuits on a null `hashPrevBlock` — match the header preimage against chainparams' genesis,
then hand it `hashGenesisBlock` as its id. `CheckCtamProofOfWork` is never reached, and would return
`BRANCH_STATE_MISMATCH` on a null `pindexPrev` anyway
([`validation.cpp:133`](../../../../../src/validation.cpp)).

The proof that *is* performed happens in two forms:

- the one-shot startup self-check at [`init.cpp:2106`](../../../../../src/init.cpp), which derives
  genesis from S0 through `GetGenesisPowHash` and compares against `hashGenesisBlock`;
- `CommitCtamGenesis()` itself, which makes the same comparison on the digest the commit produced,
  every time genesis is committed (§4).

Together these are the complete answer to [`../STATUS.md`](../STATUS.md) C-03.

---

## 4. Genesis is committed: the S0 to S1 transition

Genesis's work runs on a trunk overlay over S0, and that overlay is **committed** at
`(0, hashGenesisBlock)`. `CommitCtamGenesis()`
([`ctam_sync.h`](../../../../../src/node/ctam_sync.h),
[`ctam_sync.cpp`](../../../../../src/node/ctam_sync.cpp)) is the single implementation. It refuses a
trunk that is not at S0, and it compares the digest CTAM derives against chainparams'
`hashGenesisBlock` before letting the commit stand — so **committing genesis and proving the CTAM
server derives this network's genesis are one call.** The header comes from chainparams rather than
the block index, so it can run before the index holds genesis, which a rebuild does.

Four call sites, all of them "the trunk is at S0 and the chain starts here":

| Site | When |
|---|---|
| `EnsureCtamAlignedTo` | after the reset+replay fallback; the replay then starts at height 1 onto a trunk that already names a block |
| `CtamChainRebuildSession` | `-reindex`/`-loadblock` on a trunk the node can no longer interpret. The rebuild derives every id after its base, so its base must be a committed block — and genesis's id is configuration, not a rebuild output |
| `CtamNodeSync::CommitConnectedBlock` | `pindex->nHeight == 0`: the one commit whose base is asserted by identity rather than by a `(height, hash)` pair |
| `ResetCtamStateForTest` | the unit suite has no `init.cpp` to reconcile for it, so every fixture would otherwise start on a trunk that names no block |

What follows:

- **S1 exists**, as a committed trunk state with a real identity.
- **The commit ladder reads `N commits ⟺ height N−1`**, and zero commits means **no height** —
  which is what the `Option` said all along.
- **Height 0 is an ordinary rewind target.** The journal names it, so forks at genesis, block-1
  replay and `submitheader` for a genesis-parented header are ordinary rewinds. The verification
  guard refuses `rewind_height < 0` rather than `<= 0`
  ([`ctam_miner.cpp`](../../../../../src/node/ctam_miner.cpp)). A rewind *below* genesis, to S0, has
  no height to name — and since CTAM 0.7.2 that absence is how it is named (§5), so it is a rewind
  target too.
- **A height-0 parent takes the ordinary path**, which checks the parent hash and the context size
  like every other height and forks with the same `(height, hash)` tip precondition — so the one
  path that used to fail open now fails closed by the same mechanism as all the others. There is no
  genesis-shaped special case left in header verification.
- **Nothing needs to name S0 by height.** Genesis's own journal entry carries `prev_height: None`,
  which is correct rather than awkward: there is no earlier block.

### 4.1 The cost is a re-mine and a rebuild

**Genesis is mined. Always.** `nNonce` is a searched value (§3), and the standing procedure for any
change that touches genesis's header or the state its work is taken against is: **re-mine each
network's genesis, re-pin the `chainparams.cpp` constants, rebuild every derived chain.** A change
does not get to skip that on the argument that it would probably land on the same digest — the
mining function is what produces genesis's id, and the only way to know what it produces is to run
it.

Committing genesis moves the trunk, so block 1's work runs from S1 instead of S0 and **every block
id from height 1 upwards changes.** Blocks are a sequence of CTA-SHA256 states, each taken against
the state its parent produced, so moving the root moves everything under it.

So the work is:

1. re-mine each network's genesis and update the `chainparams.cpp` constants;
2. invalidate CTAM-mined test chains and cached functional datadirs, and regenerate every pinned
   id — `TestChain100Setup`'s height-100 tip among them.

**BNG has no network** — no mainnet, no testnet, no user with coins, no deployed peer to fork away
from — so that is the whole of it. Bounded, mechanical, and previously executed for the same reason
when `nHeight` was added to the header ([`ChangeLog.md`](../ChangeLog.md)). **Not a hard fork, and
not an argument against anything.**

---

## 5. Reaching S0 once genesis is committed

Deriving genesis needs **S0** as its base, and a rewind to height 0 lands on **S1**. Two roads
reach S0, and they differ in what they require:

- **`AdminReset`** reseeds the trunk from configuration, so it reaches S0 from any state, at any
  history, and costs nothing to say. `GetGenesisPowHash` uses it: save → reset → derive → load,
  skipped entirely when `canonical_zero` already holds — a fresh datadir, which is every functional
  test run. BNG always resets to the floor size, so the reset always lands on S0, and the
  postcondition is checked against `network_s0_hash` rather than assumed.
- **Undoing genesis's own commit** — a pure pop of one journal entry, **released in CTAM 0.7.2**.
  Nothing about the state ever made it impossible: commit is a GF(2) flip, so the operand is a
  complete undo record, and the entry already recorded the previous context seed and the previous
  `trunk_hash` (for this entry, the reset origin). What was missing was a way to *name* the target.

### 5.1 How S0 is named: the absence is the address

`POST /branches/{key}/rewind` takes **`back_to_height: null` together with
`back_to_block_hash: null`**, and that pair means S0. The rules, which are the ones to code
against:

| | |
|---|---|
| Both fields null | targets S0 |
| One null, the other set | `422` — there is no half-named target |
| A fabricated `(0, 00…00)` pair | `409` — S0 is reachable only by the null form |
| `num_of_commits` | optional cross-check as always, but for S0 it must equal the **whole retained depth**, since the jump unwinds the entire journal |
| `back_to_context_size` | still required and still asserted; it must be the size S0 held |
| `/status.rewind_can_reach_s0` | `true` while the genesis-side operand is retained. Once `rewind_history_depth` evicts it the flag is `false` and asking for S0 answers `409` |
| `/status.rewind_oldest_height` | `null` for an S0 floor *and* for an empty runway — `rewind_can_reach_s0` is what separates those two |

Committing the untouched branch is an ordinary pure pop, and what it lands on is S0 by every
observable: the same trunk bits, the same context seed, the recorded reset `trunk_hash` restored,
`bng_height`/`bng_block_hash` back to absent, and the journal consumed to `rewind_depth: 0`.

**It is not a reset, and the difference is the journal.** A reset *discards* the retained journal;
this *consumes* it, as the undo record it always was. That also means the genesis-side operand
counts toward `rewind_usable_depth` now, so that number is one larger than a 0.7.1 server reported
for the same history.

A replacement block committed onto S0 — a reorg of block 1 — journals an operand with no parent
checkpoint in turn, and is rewindable to S0 on the same terms. So the ladder in §4 closes: every
state the trunk can reach forward, it can leave backward, S1 included.

### 5.2 What is not yet established

The node is written against 0.7.1. Nothing in this section says what BNG *does* today, only what
the CTAM server now offers, and the difference matters here more than usual:

- `CtamRestClient::Rewind()` / `RewindBranch()` have to be able to send an explicit null pair —
  an **omitted** field is not the same wire value as an explicit `null`.
- The status DTO should carry `rewind_can_reach_s0` rather than inferring an S0 floor from a null
  `rewind_oldest_height`, which cannot distinguish it from an exhausted runway.
- `EnsureCtamAlignedTo()` may now reach S0 by rewind where it falls back to reset + replay at the
  height-zero boundary.

**Every behavioural claim on the BNG side is unverified against 0.7.2, and the suite has to be
re-run from scratch before any of it is treated as established** — including the acceptance tests
for the two roads above
([`ctam_chained_trunk_hash.py`](../../../../../test/functional/ctam_chained_trunk_hash.py) cases 3
and 4). This section will be revised once that has happened; until then, read it as the server-side
contract only.

The startup self-check has a cheaper option available and does not currently take it: compare the
**committed** genesis id against `hashGenesisBlock` instead of re-deriving from S0. Worth doing only
if the self-check shows up in a measurement — see [`CLAUDE.md`](../../../../../CLAUDE.md) on cost
claims.

---

## 6. Vocabulary, and two framings that are wrong

Write **"the initial trunk state"** or **S0**. **"Pre-genesis"** is a good informal gloss and is
welcome where it helps: it says *before any block* — the block is null, the metadata void — which
is exactly the thing that has no height. Do not write **"the zero state"**: it reads as "the state
at height zero", which is the conflation this document exists to prevent. `AdminReset` keeps its
name in code — quote it exactly and say what it means in prose.

**"Genesis is exempt from mining, or from proof-of-work."** False; §3 is the evidence. The claim
survives only because regtest's nonce is 0 and because the header path does not re-derive a proof it
already has.

**"Keep genesis uncommitted, and let S0 be named `(0, <genesis id>)`."** Rejected, and it was the
worst idea in this GIP's history. The proposal was to let a caller supply a checkpoint pair to
`reset_state` so bitcoind could label any unlabelled trunk it found. It would have made the failing
tests pass and changed no block ids — and it would have written the false equation "S0 = height 0"
into CTAM's persisted state, where it becomes permanent and load-bearing. A reset reproduces S0
exactly, so that label is one any fresh trunk would wear without having earned it: a green suite
bought at the price of cementing the bug. Do not re-propose it.

---

## 7. Records elsewhere that still describe the old model

Not fixable from this file; listed so they are not read as authority.

- Prose attributing the height-0 boundary to CTAM — "a genesis-boundary 409 **by contract**", "CTAM
  durable reset failed at the genesis boundary" — misdescribes which component holds the rule. See
  §1.4: CTAM has no such rule and never had one. CTAM's own "genesis boundary" test fixture is
  misnamed for the same reason; it is the *reset* boundary, and the identical failure would occur at
  any starting height.
- Comments and prose saying the first commit after a reset is retained but **not rewindable**, or
  that a rewind to S0 has nothing to name, describe a 0.7.1 server. They are stale as of 0.7.2 (§5)
  — including the node-side reset-plus-replay fallback at the height-zero boundary, which is a
  choice the node still makes and no longer a limit it is under. The vendored server pages carry the
  new contract: [`doc/ctam/api/04-branches.md`](../../../../ctam/api/04-branches.md#rewinding-to-s0),
  [`doc/ctam/state-algebra.md`](../../../../ctam/state-algebra.md) §5 and §7.
- [`block.h`](../../../../../src/primitives/block.h) points at
  `doc/bng/gip/accepted/GIP-0003-.../add-block-height-into-header.md`, and
  `doc/bng/gip/accepted/` no longer exists. Seven source files
  ([`chain.h`](../../../../../src/chain.h), [`validation.cpp`](../../../../../src/validation.cpp),
  [`validation.h`](../../../../../src/validation.h),
  [`block.h`](../../../../../src/primitives/block.h),
  [`ctam_sync.h`](../../../../../src/node/ctam_sync.h),
  [`ctam_miner.h`](../../../../../src/node/ctam_miner.h),
  [`pow.h`](../../../../../src/pow.h)) plus three GIP-0003 documents link into it. Unrelated to
  genesis, pervasive, worth one sweep.
