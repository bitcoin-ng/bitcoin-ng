# 08 — Genesis is height 0; the trunk's initial state has no height

**The error, in one sentence:** the trunk's initial state has *no height* — the field is absent,
not zero — and the code substitutes height 0 for that absence, which collides with genesis, a real
block that genuinely is at height 0.

Both type systems already say it correctly:

| Layer | Declaration | Says |
|---|---|---|
| CTAM | `pub bng_trunk_metadata: Option<BngTrunkMetadata>` (`ctam/src/state/machine.rs:213`) | a trunk may have **no** height |
| bitcoind | `std::optional<uint64_t> bng_height;` ([`ctam_client.h:112`](../../../../../src/crypto/ctam_client.h)) | same |

Then the predicates throw that away:

```cpp
bool IsCtamZeroBlockState(const CtamRestClient::StatusResult& status)
{
    return status.trunk_key == 0 && !status.bng_height && !status.bng_block_hash;
}
```
([`ctam_sync.cpp:80`](../../../../../src/node/ctam_sync.cpp), and again at
[`ctam_miner.cpp:42`](../../../../../src/node/ctam_miner.cpp))

`!status.bng_height` reads **absent** and every caller then treats it as **0**. `nullopt` is not a
number. This document says what the three states actually are, inventories every site that
conflates two of them, and records the fix.

> **CTAM 0.7.0 supplies the missing half.** The predicate above tries to recognise S0 by its
> *shape* because S0 had no *identity* to compare against. CTAM-0008 gives it one:
> `trunk_key` became a chained 32-byte `trunk_hash`, and S0's value is derivable by BNG from
> public configuration. The predicate becomes `IsCtamInitialState()` — a computed comparison that
> never *infers* the answer from height. See [§1.1](#11-ctam-070-gives-s0-an-identity), which is where the
> consequences for the rest of this document are worked through. It does **not** remove the need
> to commit genesis (§7); it removes the reason the substitution was tempting.

---

## 1. Three states, three names

Most of the confusion in this area comes from two names doing three jobs. The three states are
distinct and none of them is optional:

| # | State | Height | Identity (CTAM ≥ 0.7.0) | What it is |
|---|---|---|---|---|
| **S0** | **Initial trunk state** | **none** — `None` / `nullopt` | `trunk_hash == S0`, **computable by BNG** | A fresh trunk of some context size, seeded from the resize seed blob. No block has been hashed into it. |
| **S1** | **Genesis's state** | 0 | a chained `trunk_hash`, observable but not derivable | S0 with genesis's CTA-SHA256 writes applied. |
| **S2** | **Block 1's state** | 1 | likewise | S1 with block 1's writes applied. |

S0 is not "height 0" and it is not "height −1" either. **It has no height, because height counts
blocks and no block is in it yet.** Asking for its height is a category error, which is exactly
why the field is an `Option`.

Note what the identity column does and does not do. It gives every row a name that is not a
height — so "which state is the trunk in?" and "which block does it hold?" stop being the same
question, which is the conflation this document is about. It does not make S1 exist; only
committing genesis does that (§7).

### 1.1 CTAM 0.7.0 gives S0 an identity

Everything in §1 was written against a CTAM whose trunk carried no identity. CTAM-0008 (shipped in
0.7.0, spec at `ctam/doc/proposals/CTAM-0008-trunk-hash-identity/`) changes that, and it changes
exactly one thing in this document's model: **S0 stops being a shape you guess at and becomes a
value you compute.**

```
S0 = TaggedHash("BNG/CTAM/TrunkS0/1",
                context_size ‖ resize_seed_blob_sha256 ‖ seed_empty_trunk)
```

**The tag and the seed blob digest belong in `chainparams`; only `context_size` is read live.**
CTAM-0008 §4 says as much, and the reason for the tag specifically is that it carries a *version*:
CTAM bumps `/1` → `/2` if the preimage encoding ever changes, and an encoding change is exactly the
event that must not be able to make two nodes silently agree. Keeping it beside the seed digest
makes S0 wholly a function of chain parameters plus the live context size, so a future migration is
a chainparams edit with a per-network answer rather than a code change that moves every network at
once. `context_size` cannot be pinned: the trunk is resizable, and S0 is defined for whatever size
the trunk currently holds.

All three preimage inputs are also on `GET /status` — `seed_empty_trunk` was added to the route for
precisely this purpose — but the two that come from `chainparams` are *compared against* the
reported values rather than taken from them. Taking them from the response would make the check
tautological; that is the difference between asking "is this server at its own S0?" and "is this
server at **this network's** S0?". The full encoding, and the fixed vectors a C++ implementation must reproduce, are
vendored at [`doc/ctam/api/08-data-models.md`](../../../../ctam/api/08-data-models.md#trunk-identity-the-cross-repo-encoding).

**What this settles.**

- **The shape test becomes a comparison.** `IsCtamZeroBlockState` asked
  `trunk_key == 0 && !bng_height && !bng_block_hash`; `IsCtamInitialState()` asks
  `status.trunk_hash == ComputeCtamS0(params, status)`. The new form never *infers* the answer from
  height, so the absent-vs-zero substitution has nowhere left to hide in it. That is the whole of
  §6.4, fixed at the root rather than guarded around.

  It does still assert the checkpoint metadata is **absent**, and the distinction is the point: the
  identity is established first, by the hash, and absent metadata is then an invariant *given* S0
  rather than evidence *for* it. A trunk at S0 has had no block hashed into it, a reset clears the
  metadata, and every commit moves the identity off S0 — so a response carrying both is
  self-contradictory, and refusing it is fail-closed. Inferring S0 from missing height is the bug;
  requiring missing height given S0 is not.
- **The two dropped qualifiers are now inside the hash.** §6.4's complaint was that "S0" silently
  ignored the context size and the seed blob. Both are S0 inputs. A trunk at the initial state with
  the *wrong* context size, or seeded from a different blob, no longer compares equal — which
  retires §6.1 defect 3 and makes `canonical_zero`'s hand-rolled extra size check redundant rather
  than exemplary.
- **"Could not determine" is gone.** `trunk_key == 0` meant *unknown* in three separate load arms,
  and a pre-v3 state file loaded that way regardless of how much history it had. `trunk_hash` is
  recorded, not inferred, and `STATE_FORMAT_VERSION` 6 refuses every earlier format outright. The
  specific way this predicate could be wrong — a machine with real history presenting as fresh —
  is now unreachable.
- **A fail-closed fork at S0 becomes possible.** §6.1 defect 2 is that the height-0 path creates
  its branch with `CreateBranch()` and no tip precondition, because S0 has no `(height, hash)` pair
  to pair against, making it the one path that fails *open* on a trunk that moved under it.
  `POST /branches` still takes only `expect_height`/`expect_block_hash`, so the precondition itself
  is still inexpressible — but `GET /branches/{key}` now returns `parent_trunk_hash`, so the caller
  can fork and then assert the fork's parent was S0. One extra round trip converts an open failure
  into a closed one. That is a genuine repair the old API could not offer.

**What this does not settle — read this part before assuming the problem is gone.**

- **S1 still does not exist.** `trunk_hash` names states; it does not create them. Genesis's
  transition is still performed and discarded at
  [`ctam_miner.cpp:302-304`](../../../../../src/node/ctam_miner.cpp), block 1's work still runs
  from S0, and §6.2's cliff at the first commit is untouched. §7 remains the fix.
- **`trunk_hash == S0` means "no commits since the last reset", not "no commits ever."**
  CTAM-0008 §8 records this honestly and so must this document: a reset at the same
  `context_size` reproduces the same S0, so a node that reset away real history is
  indistinguishable from a fresh one. That is harmless — `reset_state` rebuilds byte-identical
  content, so the states really are equal — but it means the predicate answers a question about
  *state*, never about *history*. Any caller that wants "this node has never mined" needs a
  different source.
- **S1+ is not computable by BNG.** The chain covers the branch overlay, which only a CTAM server
  that replayed the same blocks has. BNG caches and compares those; it cannot derive one, and must
  not start naming rewind targets by hash. Rewind lineage stays `(height, block_hash)`.
- **Block ids do not change.** Worth stating because "coupled release, discard the state directory"
  reads like it might. `trunk_hash` is metadata *about* trunk mutations; it is not an input to
  CTA-SHA256. Replaying the same blocks produces the same trunk states and the same digests. The
  rebuild in §7.1 is caused by committing genesis, and by nothing in CTAM-0008.

  *Checked, not reasoned:* `trunk_hash` appears in `ctam/src/state/` and `ctam/src/server/rest/`
  and **nowhere in `ctam/src/crypto/`**; `BranchState::cxor` takes `(&TrunkState, input_bytes)`,
  reading the trunk's *bits* and not its identity. There is no path by which the identity could
  reach a digest.

**The observability argument, which is the reason this matters beyond one predicate.**
`trunk_hash` moves on every commit — checkpointed or not — and on nothing else. The sequence of
values a CTAM server reports therefore *is* the sequence of trunk mutations it performed, in order,
readable from outside. Until now "which trunk state was this CTA-SHA256 digest computed against?"
had no answer expressible in a log line or a test assertion: a digest alone is meaningless without
the state it was taken against, and BNG could only assert the pairing from metadata it had itself
supplied. `(trunk_hash, digest)` is a complete statement. The consequences for the functional suite
are large enough to have their own document —
[`../tests/trunk-hash-test-reaudit.md`](../tests/trunk-hash-test-reaudit.md).

---

S0 → S1 is a state transition produced by hashing a block, identical in kind to S1 → S2. Genesis
is the block that makes it. The current code performs that transition and then **discards the
result**, leaving the trunk at S0 while calling it height 0. So today:

- the name "height 0" is attached to **S0**;
- **S1 does not exist anywhere** — it is computed and thrown away at
  [`ctam_miner.cpp:302-304`](../../../../../src/node/ctam_miner.cpp) with `keep_branch=false`;
- block 1's work therefore runs from **S0**, not from S1.

Everything in §5 and §6 follows from that one substitution.

### The CTAM server's view: heights are origin-free

Everything above is a **BNG-layer** statement. The CTAM server does not share the model, and it is
worth knowing exactly how little it shares, because it decides how much of §7 is a CTAM change.
(Answer: none of it.)

**CTAM has no genesis block.** No genesis constant, no height-0 special case, no chain validation.
`bng_height: u64` is opaque data BNG hands to `POST /branches/{key}/commit`; the engine only checks
that the heights and hashes it was told chain together. The REST commit path validates that
`bng_height` and `bng_block_hash` arrive *together* and that the hash is 64 hex characters
(`src/server/rest/branches.rs:234-254`) — **no `> 0` check, no monotonicity check, no "must be
parent + 1" check.**

There are two index spaces, and the 0-vs-1 question belongs to neither:

| Space | Base | Where it shows up |
|---|---|---|
| The journal array `committed_branch_stack: Vec<..>` | ordinary **0-based** Rust/C | index 0 is the oldest entry; trimming drains from the front (`machine.rs:636-644`) |
| BNG height | **no base at all** | never an array index, never compared against 0 |

No rewind path ever names an index. It walks `.iter().rev().take(steps)` (`machine.rs:1411-1416`,
`:1184`), so `steps` is a **cardinality, not an offset** — there is no place to make an off-by-one
against. The single bridge between the two spaces is:

```rust
let steps = tip_height - back_to_height;   // machine.rs:1365
```

A *difference* of heights, so the origin cancels. Whether BNG numbers genesis 0, 1, or 1000, the
count of journal entries is identical. `num_of_commits` is then only an assertion that the caller
agrees (`machine.rs:1366-1376`), and the rewind target is **read** from the oldest popped entry's
`prev_height` (`machine.rs:1426-1438`), never computed from the tip.

**So CTAM is neither 0-based nor 1-based in height — it is origin-free by construction.** The
numbering argument is entirely BNG's to have. CTAM will commit whatever heights it is handed, and
committing genesis at height 0 (§7) requires no CTAM change at all.

**Height 0 is a first-class value on disk, not a sentinel.** This is where a "0 means absent" bug
would normally hide, so it was checked directly:

- `prev_height: Option<u64>` is bincode-derived (`src/state/store.rs:88-101`) — `None` is a tag
  byte, not the value 0. A journal entry with `prev_height: Some(0)` round-trips correctly.
- The live trunk's "no checkpoint" sentinel is `u64::MAX`, not 0 (`store.rs:348`, read back at
  `store.rs:713`).

A trunk sitting at height 0 and a rewind target of height 0 both survive a restart. **CTAM is
already 0-safe**; the conflation in §5 is bitcoind's alone.

**Rewinding *at* height 0 is impossible, and correctly so.** `back_to_height >= tip_height` is
rejected as `InvalidRequest` (`machine.rs:1359-1364`). At tip 0 there is no smaller height to name.
Rewinding *to* height 0 is a different question, and the answer is yes — **if height 0 was itself
committed.** That is §7 restated from the server's side.

**The one genuine coupling to height semantics: density.** `steps = tip_height - back_to_height`
bakes in *one commit == exactly +1 height*, and nothing enforces it. Commit heights 1, 2, 5 and
then rewind 5 → 2: `steps` computes 3 while only 2 entries separate them, the walk runs off the
bottom of the stack, and the answer is `HistoryMismatch`. The chain validation itself is pure
`(height, block_hash)` pair-matching and would be fine — it is the count *derived by arithmetic*
that breaks. BNG must commit dense, consecutive heights. Nothing states this anywhere else.

**The fencepost, stated properly.** Heights are fence posts; journal entries are the panels
between them. A rewind names two posts and consumes the panels between. The bottom panel has a post
at its top end only — the machine did not exist when the parent post was planted — which is why
the first commit after a reset gets `prev_height: None` (`machine.rs:1632`) and why
`rewind_usable_depth` is `rewind_depth − 1` while that entry is still in the window. Once the tip
passes `rewind_history_depth` (288) and trimming drains it from the front, every survivor has a
real parent and the two are equal. **The gap closes on its own.** CTAM says this itself:

> Callers must plan against `rewind_usable_depth`, never against this number.
> (`machine.rs:30`, on `DEFAULT_REWIND_HISTORY_DEPTH`; see also the `RewindRunway` doc at `:333-337`)

Two consequences worth recording:

- **CTAM's own "genesis boundary" test is misnamed.** It is the *reset* boundary. The chain in
  that fixture starts at height 1 with nothing before it, and the identical failure would occur if
  it started at 500. The fixture chooses to start at 1 (`test_rest_e2e.py:282`,
  `range(1, num_blocks + 1)`); that is a test convention, not an engine rule. It is the same
  misattribution catalogued at §5 — a BNG convention read back as a CTAM contract.
- **A commit without checkpoint metadata clears the entire stack** (`machine.rs:1646-1650`), so
  rewind history is not merely bounded by 288 — it is destroyed outright by any unlabelled commit.

### Vocabulary rule for this GIP

Write **"the initial trunk state"** or **S0**. Do not write "the zero state" — it reads as "the
state at height zero," which is the error this document exists to correct. The identifiers
`parent_is_zero_state` and `AdminReset` keep their names in code; quote them exactly, and say what
they mean in prose. `IsCtamZeroBlockState` is the exception — it is **renamed** to
`IsCtamInitialState()` under §1.1, because the rename is not cosmetic: the new function computes S0
and compares, where the old one pattern-matched a shape. Quote the old name only when describing
what the code did before.

---

## 2. Genesis is at height 0

Settled, consistent across the codebase, and not up for debate. Height counts **ancestors**;
genesis has none, so it is 0.

| Where | Code | Says |
|---|---|---|
| Block index default | `int nHeight{0};` ([`chain.h:154`](../../../../../src/chain.h)) | an index with no parent is 0 |
| Index assignment | the `+1` rule runs only when a parent lookup succeeded ([`blockstorage.cpp:260`](../../../../../src/node/blockstorage.cpp)) | genesis's null `hashPrevBlock` misses, so the initializer stands |
| Index consistency check | `pindex->pprev == nullptr \|\| pindex->nHeight != pindex->pprev->nHeight + 1` ([`blockstorage.cpp:505`](../../../../../src/node/blockstorage.cpp)) | a null-parent index is exempt from `+1` |
| Header field | `//! Absolute height this block *claims* to be at; genesis is 0.` ([`block.h:58`](../../../../../src/primitives/block.h)) | stated outright |
| Enforcement | `GetGenesisPowHash` throws unless `genesis.nHeight == 0` ([`ctam_miner.cpp:239`](../../../../../src/node/ctam_miner.cpp)) | checked at runtime |

So `CBlockIndex::nHeight` and `CBlockHeader::nHeight` agree on genesis, as
[`06-header-validation.md`](06-header-validation.md) requires of every block.

**Renumbering genesis to height 1 is not on the table and would fix nothing.** The defect is the
absent-vs-zero conflation in §1, which survives any renumbering. It would also touch
`getblockhash(0)`, `GetAncestor(0)`, halving arithmetic, prune boundaries, assumeutxo heights and
BIP9 windows for no gain.

### 2.1 But nothing *sets* it

[`CreateBNGGenesisBlock`](../../../../../src/kernel/chainparams.cpp) sets every other consensus
field explicitly — `nMajorWorkCtxSize` and `nMinorWorkRounds` at `chainparams.cpp:124-125` — and
never touches `nHeight`. Genesis inherits `0` from `SetNull()`
([`block.h:94`](../../../../../src/primitives/block.h)). The invariant holds by default-
initialization and is asserted in a different translation unit. It should be set where the other
fields are set.

---

## 3. Genesis is an ordinary block — it is mined, and it is CTA-hashed

There is a persistent claim in comments and prose that genesis is exempt from mining or from
proof-of-work. **It is false.** Nothing about genesis's header is special; every field is either a
normal mined value or the trivial consequence of having no parent:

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

([`chainparams.cpp:91-127, 197`](../../../../../src/kernel/chainparams.cpp); testnet's nonce is
105906 at `chainparams.cpp:295`)

Its proof is produced by exactly the two calls every other header gets —
`BuildCtamHeaderMiningWork(genesis)` then `PostCtaSha256Message(...)`
([`ctam_miner.cpp:302-304`](../../../../../src/node/ctam_miner.cpp)). There is no special-cased
digest, no sentinel, and no second hash function. **Genesis is mined by CTA-SHA256 through the
CTAM server, like every other BNG block.**

### 3.1 Where the folklore comes from

Regtest genesis has `nNonce = 0` ([`chainparams.cpp:636`](../../../../../src/kernel/chainparams.cpp),
`nBits = 0x207fffff`). It is mined — it simply succeeded on the first attempt under a max-easy
target. Anyone reading only the regtest line concludes genesis is unmined. It is not.

### 3.2 Genesis's proof is never re-checked on the header path

Recorded because it is easy to mistake for evidence that genesis has no proof. It has one; the
node just does not re-derive it per header. [`validation.cpp:4490-4494`](../../../../../src/validation.cpp)
short-circuits on a null `hashPrevBlock`: match the header preimage against chainparams' genesis,
then hand it `hashGenesisBlock` as its id. `CheckCtamProofOfWork` is never reached, and would
return `BRANCH_STATE_MISMATCH` on a null `pindexPrev` anyway
([`validation.cpp:133`](../../../../../src/validation.cpp)).

The proof that *is* performed is the one-shot startup self-check at
[`init.cpp:2056-2069`](../../../../../src/init.cpp), which derives genesis from S0 and compares
against `hashGenesisBlock`. This closes [`../STATUS.md`](../STATUS.md) C-03: those two sites are
the complete answer.

---

## 4. What the code does today

Genesis's transition S0 → S1 is performed and discarded, and S0 is then labelled height 0:

- `GetGenesisPowHash` derives genesis's digest with `keep_branch=false`
  ([`ctam_miner.cpp:304`](../../../../../src/node/ctam_miner.cpp)) — the overlay carrying S1 is
  dropped.
- `CtamNodeSync::CommitConnectedBlock()` returns early at height 0
  ([`ctam_sync.cpp:324-332`](../../../../../src/node/ctam_sync.cpp)) — genesis is never committed.
- Block 1 therefore commits onto S0 directly, and the commit ladder reads *N commits ⟺ height N*.

That ladder is the reason the substitution exists. Under the correct model — genesis committed
like every other block — it reads *N commits ⟺ height N−1*, with zero commits meaning **no
height**. The current numbering is bought by refusing to commit one block, and paid for in §6.

---

## 5. Every site that encodes the substitution

Change the convention and these are the edit sites. The **0.7.0** column records which of them
§1.1 already resolves, so the two changes are not confused: a site marked *dissolved* needs no
genesis-convention work because the identity comparison removed the conflation outright.

| # | Site | What it encodes | 0.7.0 |
|---|---|---|---|
| 1 | [`ctam_sync.cpp:80`](../../../../../src/node/ctam_sync.cpp) | `IsCtamZeroBlockState` — shape test for S0 | **dissolved** → `IsCtamInitialState()`, one shared definition |
| 2 | [`ctam_miner.cpp:42`](../../../../../src/node/ctam_miner.cpp) | **a second, independent copy of the same function** | **dissolved** — the duplicate goes with the rename |
| 3 | [`ctam_miner.cpp:58`](../../../../../src/node/ctam_miner.cpp) | `RequireCtamTrunkState`: `expected_height == 0 && IsCtamZeroBlockState(status)` ⟹ aligned | still encodes it — the `expected_height == 0` half survives the rename |
| 4 | [`ctam_miner.cpp:603-605`](../../../../../src/node/ctam_miner.cpp) | `parent_is_zero_state` — see §6.1 | defects 2 and 3 repairable now; the site itself only goes with §7 |
| 5 | [`ctam_sync.cpp:94`](../../../../../src/node/ctam_sync.cpp) | `EnsureCtamAlignedTo`'s `matches_target` | still encodes it |
| 6 | [`ctam_sync.cpp:222-225`](../../../../../src/node/ctam_sync.cpp) | import base selection | `trunk_is_usable` becomes an S0 comparison; the height-0 reading stays |
| 7 | [`ctam_sync.cpp:324-332`](../../../../../src/node/ctam_sync.cpp) | the height-0 commit skip | untouched — this is the one §7 exists to delete |
| 8 | [`ctam_sync.cpp:119-121`](../../../../../src/node/ctam_sync.cpp) | "genesis-boundary 409 by contract"; rewind only to `nHeight > 0` | untouched; the prose misattribution is still wrong |
| 9 | [`ctam_miner.cpp:721`](../../../../../src/node/ctam_miner.cpp) | `rewind_height <= 0` refusal | untouched |
| 10 | [`ctam_miner.cpp:706`](../../../../../src/node/ctam_miner.cpp) | `direct_historical_parent` requires `expected_parent_height > 0` | untouched |
| 11 | [`ctam_miner.cpp:251-253`](../../../../../src/node/ctam_miner.cpp) | `canonical_zero` — the *one* site that also checks context size | **dissolved** — context size is an S0 input, so the extra check is subsumed |
| 12 | [`ctam_block_solver.py:255-259`](../../../../../test/functional/test_framework/ctam_block_solver.py) | `common["height"] == 0` raises | untouched |

**CTAM itself is not on this list, and that is the point** — see §1, *The CTAM server's view*, for
why it cannot be. Grepping `ctam/src` for genesis, height 0, or zero-state returns exactly one
hit — `src/server/rest/crypto.rs:393`, an unrelated comment about Bitcoin's mainnet `nBits`.
CTAM has an `Option` that is sometimes `None`. Every
"genesis boundary" in this system is a bitcoind-side convention projected onto it. Prose that
attributes the boundary to CTAM — [`ctam_sync.cpp:119-120`](../../../../../src/node/ctam_sync.cpp)
("a genesis-boundary 409 **by contract**") and
[`ctam_sync.cpp:418`](../../../../../src/node/ctam_sync.cpp) ("CTAM durable reset failed at the
genesis boundary") — misdescribes which component holds the rule.

---

## 6. What the substitution breaks

### 6.1 `parent_is_zero_state` does not check what its name says

```cpp
const bool parent_is_zero_state{
    expected_parent_height == 0 && IsCtamZeroBlockState(status)
};
```
([`ctam_miner.cpp:603-605`](../../../../../src/node/ctam_miner.cpp))

It reads "the parent is genesis, therefore the trunk holds the parent's state." The trunk holds
**S0**; genesis's state is **S1**. The predicate is true only because S1 is discarded, so it
asserts an equality the code manufactures rather than one it observes. Four defects follow:

1. **The parent's identity is never checked.** Every other path compares
   `*status.bng_block_hash == expected_parent_hash.ToString()`
   ([`:612-613`](../../../../../src/node/ctam_miner.cpp)). This one cannot — S0 carries no hash —
   so it does not. The flag is true for *any* `expected_parent_hash` whose height is 0.
2. **It drops the paired precondition.** At
   [`:649-651`](../../../../../src/node/ctam_miner.cpp) the branch is created as
   `client.CreateBranch()` with no checkpoint, where every other path passes
   `(*status.bng_height, *status.bng_block_hash)`. The comment at
   [`:526-527`](../../../../../src/node/ctam_miner.cpp) says that pairing is what makes a
   concurrent tip movement "a typed, fail-closed tip-mismatch." This is the one path with nothing
   to pair against, so it is the one path that fails **open** on a trunk that moved under it.
   *Repairable since CTAM 0.7.0* — `POST /branches` still accepts only a height/hash precondition,
   but `GET /branches/{key}.parent_trunk_hash` reports which trunk generation the fork actually
   landed on, so the path can assert it forked from S0 after the fact. See §1.1.
3. **No context-size check.** The retained-branch path checks it
   ([`:598-599`](../../../../../src/node/ctam_miner.cpp)); `GetGenesisPowHash` checks it via
   `canonical_zero` ([`:251-253`](../../../../../src/node/ctam_miner.cpp)). This path assigns
   `branch_context_size = status.context_size` ([`:654`](../../../../../src/node/ctam_miner.cpp))
   and never uses it, because `parent_is_zero_state` short-circuits past both
   `replay_known_lineage` and the rewind ([`:687`](../../../../../src/node/ctam_miner.cpp),
   [`:697`](../../../../../src/node/ctam_miner.cpp)) and lands directly on the post at
   [`:752-753`](../../../../../src/node/ctam_miner.cpp). A trunk at S0 with the **wrong** context
   size is accepted as genesis's state. **Fixed by CTAM 0.7.0** — `context_size` is an input to
   S0, so a differently-sized initial trunk simply does not compare equal, and every site that
   asks "is this S0?" gets the size check for free rather than remembering to write one.
4. **It is the only handling height 0 gets.** With `direct_historical_parent` requiring
   `expected_parent_height > 0` and the rewind guard requiring `rewind_height > 0`, height-0
   parents have exactly one path and it works only while the trunk has not moved.

**Reachability, stated honestly.** Defects 1 and 2 are not attacker-reachable through the header
path today: `expected_parent_height`/`_hash` come from a real `pindexPrev`
([`validation.cpp:150-155`](../../../../../src/validation.cpp)) and only genesis has height 0 in
the block index. Defect 3 is reachable by an operator whose trunk was reset to a non-default
context size. What all four are, unambiguously, is a consensus predicate that does not check what
its name claims.

### 6.2 The cliff at the first commit

While the trunk sits at S0, a header whose parent is genesis verifies fine — `parent_is_zero_state`
creates an overlay directly and no rewind is needed. **The moment block 1 is committed, every such
header becomes a cannot-tell**, because reaching height 0 backwards requires naming a state that
has no name.

This is not only about forks. It is *any path needing height 0 as a parent state while the trunk
has moved past it*:

- two chains diverging at genesis — `setup_clean_chain = True` makes this routine on regtest;
- replaying a dumped block 1 onto a node whose trunk has moved (`ctam_mining_flows`);
- `submitheader` for a block whose parent is genesis (`rpc_blockchain`).

**This is a missing name, not a missing state.** The physical undo is unconditional —
`prev_context_size`, `prev_ctx_seed`, `prev_trunk_hash` and the overlay are plain values, not
`Option`. Only the BNG identity of the landing state is absent. CTAM 0.7.0 sharpens this: the
journal entry now carries the *CTAM* identity of the landing state, and a pure pop restores it
exactly — so the state has a name, and it is still not a name BNG can act on, because BNG names
rewind targets by `(height, block_hash)` and height 0 is what it cannot name. See
[`ctam-overlay-reachability.md`](../analysis/ctam-overlay-reachability.md) for the general rule
that CTAM state is always reachable.

### 6.3 Claims about the commit stack that are false

Two claims circulate — both were in an earlier draft of this document — and both are wrong:

**"The stack holds one entry per height, so height h sits at index h−1."** False.
`committed_branch_stack` is a **bounded retention window**, not a per-height journal.
`trim_committed_branch_stack()` (`ctam/src/state/machine.rs:636-644`) drains from the *front* down
to `rewind_history_depth`, default 288. The index relation holds only while total commits ≤ depth.
Any fencepost argument built on it ("N commits define N+1 states") goes with it.

**"Height 0 is the only height not represented by a commit."** False twice over.
`prev_height` is derived from `parent_metadata` — the machine's `bng_trunk_metadata` *before* the
commit (`machine.rs:1632`) — so it is `None` after **any** `AdminReset`, not only at genesis.
`GetGenesisPowHash` manufactures exactly that condition every startup
([`ctam_miner.cpp:285`](../../../../../src/node/ctam_miner.cpp)). And after 288 commits the entry
is *evicted*, so the unnamed-landing-state hole disappears and is replaced by ordinary history
exhaustion. The real condition is **"the first labelled commit onto an unlabelled trunk,"** which
recurs.

### 6.4 "The initial state" was a shape, not an identity — fixed in CTAM 0.7.0

**This was the defect; §1.1 is the fix. Recorded in full because the reasoning still governs what
the replacement must check, and because the wrong claim is quoted in several places that have not
been updated yet.**

`IsCtamZeroBlockState` tested `trunk_key == 0 && !bng_height && !bng_block_hash`. An `AdminReset`
reproduces that shape exactly ([`ctam_miner.cpp:287-289`](../../../../../src/node/ctam_miner.cpp)).
So "S0 **is** genesis's state" — asserted at
[`ctam_sync.cpp:325`](../../../../../src/node/ctam_sync.cpp) and in
[`functional-suite-tracker.md:642`](../tests/functional-suite-tracker.md) — silently dropped two
qualifiers: the **context size** must match, and the **resize seed blob** must match. Two nodes
with different seed blobs both "had the zero state" and derived different genesis ids. That is
precisely what the startup self-check at [`init.cpp:2048-2069`](../../../../../src/init.cpp)
exists to catch, and it is why `canonical_zero` checked the size while §6.1 defect 3 did not.

**Both dropped qualifiers are inputs to S0.** `TaggedHash("BNG/CTAM/TrunkS0/1", context_size ‖
resize_seed_blob_sha256 ‖ seed_empty_trunk)` covers the size, the blob, *and* a third input the old
analysis missed — `always_preseed_random_state`, which selects whether a fresh trunk is blob-filled
or zeroed. Two nodes with the *same* blob and opposite settings of that flag hold materially
different initial trunks, and every shape test in the old code called them equal. The comparison
now catches it at startup, at any context size, for any state.

So the equation "S0 is genesis's state" is now **checkable**, and it is still **false** — S0 is
genesis's *base*, and genesis's state is S1, which does not exist until §7. The identity makes the
first half honest; only committing genesis makes the second half go away.

**One qualifier remains, and it is about history rather than state.** `trunk_hash == S0` means "no
commits since the last reset", not "no commits ever": a reset at the same `context_size` reproduces
the same S0. Nothing depends on the stronger reading today, and it must stay that way.

### 6.5 One condition, five vocabularies

The same root produces five unrelated-looking symptoms, which is why it has been diagnosed
separately several times:

| Layer | What it says |
|---|---|
| bitcoind | "CTAM cannot rewind to the requested header parent" ([`ctam_miner.cpp:721-723`](../../../../../src/node/ctam_miner.cpp)) |
| bitcoind | "CTAM has no retained verification lineage for the requested header parent" ([`ctam_miner.cpp:709`](../../../../../src/node/ctam_miner.cpp)) — **a different site** |
| CTAM | `HistoryMismatch` / "no parent checkpoint to rewind to" (`machine.rs:1426`, `:1717`) |
| CTAM | a silent `break` in the runway walk (`machine.rs:1278`) — no error at all, just a shorter runway |
| Python | "predates the first checkpointed block" ([`ctam_block_solver.py:255-259`](../../../../../test/functional/test_framework/ctam_block_solver.py)) |

Only the Python message names the actual condition. Two consequences for the records:

- [`functional-suite-tracker.md:620-701`](../tests/functional-suite-tracker.md) files
  `feature_abortnode` (hits the `rewind_height <= 0` guard, `:721`) and `ctam_mining_flows` (hits
  "no retained verification lineage", `:709`) under one root cause. Related, but different code
  paths — the second never reaches the rewind guard.
- [`presync.md:133`](../analysis/presync.md) and
  [`ctam-overlay-reachability.md:434`](../analysis/ctam-overlay-reachability.md) say genesis is
  *directly reachable*; the tracker says a chain forking at genesis can *never* be verified. Both
  are true — forward from an unmoved trunk versus backward after it moved — and neither states
  which direction it means. (`presync.md:133` also cites `ctam_miner.cpp:520`; the symbol is now
  at `:604`.)

### 6.6 The stated rationale is circular

> Committing here would label the zero state as a real height-0 checkpoint and contradict every
> path that recognises it.
> — [`ctam_sync.cpp:329-330`](../../../../../src/node/ctam_sync.cpp), echoed in
> [`15-chain-rebuild.md` §4.2](../architecture/15-chain-rebuild.md)

Those paths exist *because* genesis is uncommitted. The argument is "do not commit it, because
things depend on it not being committed."

There is one non-circular interlock and it is a knot with itself: `GetGenesisPowHash` needs a trunk
at S0 to derive genesis's id, and reaches it by save → `AdminReset` → derive → `AdminLoadState`
([`ctam_miner.cpp:277-299`](../../../../../src/node/ctam_miner.cpp)). That dance exists because the
node cannot rewind to height 0 — which it cannot do because genesis is uncommitted.

No further rationale exists in this GIP.

### 6.7 Stale records

- [`15-chain-rebuild.md` §4.2](../architecture/15-chain-rebuild.md) is titled
  "`CommitConnectedBlock` **has no** height-0 guard" and says "It must return early at height 0."
  The guard shipped; it is at [`ctam_sync.cpp:324`](../../../../../src/node/ctam_sync.cpp). A
  past-tense design note formatted as an open defect.
- [`block.h:65`](../../../../../src/primitives/block.h) points at
  `doc/bng/gip/accepted/GIP-0003-.../add-block-height-into-header.md`. `doc/bng/gip/accepted/` no
  longer exists. Seven source files ([`chain.h`](../../../../../src/chain.h),
  [`validation.cpp`](../../../../../src/validation.cpp),
  [`validation.h`](../../../../../src/validation.h),
  [`block.h`](../../../../../src/primitives/block.h),
  [`ctam_sync.h`](../../../../../src/node/ctam_sync.h),
  [`ctam_miner.h`](../../../../../src/node/ctam_miner.h),
  [`pow.h`](../../../../../src/pow.h)) plus three GIP-0003 documents still link into it. Unrelated
  to genesis, pervasive, and worth one sweep.
- `IsCtamZeroBlockState` exists twice, independently
  ([`ctam_sync.cpp:80`](../../../../../src/node/ctam_sync.cpp),
  [`ctam_miner.cpp:42`](../../../../../src/node/ctam_miner.cpp)), with no shared header. The
  convention has two edit sites and nothing binds them. The `IsCtamInitialState()` rename (§1.1)
  must produce **one** definition behind a header, not two more; a computed comparison duplicated
  is worse than a shape test duplicated, because the two copies can now disagree about the
  encoding rather than merely about the shape.

---

## 7. The fix: commit genesis

**Treat genesis as what it is — an ordinary block.** Run its work onto a trunk overlay and commit
it, exactly as every other block is committed.

What follows immediately:

- **S1 exists.** Genesis's state is a real committed trunk state with a real identity,
  `(0, <genesis id>)`.
- **The ladder becomes correct**: *N commits ⟺ height N−1*, and zero commits means **no height** —
  which is what the `Option` has said all along.
- **Nothing needs to name S0**, because nothing rewinds below genesis. Genesis's own stack entry
  carries `prev_height: None` and that is now harmless and correct: there is no earlier block.
- **§6.1 dissolves.** `parent_is_zero_state` is deleted. A height-0 parent goes through the
  ordinary trunk/ancestor/rewind logic, which checks the parent hash and the context size like
  every other height.
- **§6.2 dissolves.** Forks at genesis, block-1 replay and `submitheader` at height 1 all become
  ordinary rewinds. The guards relax from `> 0` to `>= 0`.
- **`GetGenesisPowHash`'s save/reset/restore dance is *not* automatically removed.** Re-deriving
  genesis needs **S0** as its base, and a rewind to height 0 lands on **S1**. S0 remains reachable
  only by undoing genesis's own commit — the one stack entry that still carries
  `prev_height: None`, now correctly so. If the startup self-check keeps re-deriving, it keeps the
  dance. The cheaper option it unlocks is to compare the *committed* genesis id against
  `hashGenesisBlock` instead of re-deriving at all. This document does not settle which.

  **CTAM 0.7.0 makes the dance skippable in the common case, which is a third option.** On a fresh
  datadir the trunk is already at S0, and `IsCtamInitialState()` now says so exactly — so the
  save → reset → derive → load sequence can be replaced by derive-in-place whenever it holds, with
  the full dance kept only for the case where the trunk has moved. That is strictly better than
  either option above for the startup path, and it is available before §7 lands.

### 7.1 The cost is a rebuild, and that is all

Committing genesis moves the trunk, so block 1's work runs from S1 instead of S0 and **every block
id in every chain changes.** Stated plainly so nobody rediscovers it — and then weighed correctly:

**BNG has no network.** There is no mainnet, no testnet, no user with coins, and no deployed peer
to fork away from. Every chain in existence is a development or test chain. The work is:

1. re-mine each network's genesis and update the `chainparams.cpp` constants;
2. invalidate CTAM-mined test chains and cached functional datadirs.

This project has already done exactly that, for the same reason, when `nHeight` was added to the
header: *"Every network's genesis was re-mined and its `chainparams.cpp` hash updated, and every
CTAM-mined test chain and cached functional datadir was invalidated"*
([`ChangeLog.md:118`](../ChangeLog.md)). It is a known, bounded, previously-executed procedure —
**not a hard fork, and not an argument against the fix.**

### 7.2 The rejected alternative, and why it is worse

The alternative previously floated was: **keep genesis uncommitted, and let S0 be named
`(0, <genesis id>)`** — drop the rejection in `reset_state_with_request` (`machine.rs:1009`) so a
caller may supply the pair, and have bitcoind name any unlabelled trunk it finds.

It would make the failing tests pass, and it changes no block ids. **It is still the wrong fix:**
it takes the false equation "S0 = height 0" and writes it into CTAM's persisted state, where it
becomes permanent and load-bearing. Every defect in §6.4 survives — S0 is still a *shape* that any
`AdminReset` reproduces, and now that shape carries a genesis label it did not earn. It buys a
green test suite at the price of cementing the bug.

Take it only as a stopgap, and only with §7 recorded as the intended end state.

---

## 8. What is checked and what is not

Checked directly against code at the cited lines: everything in §1 through §6.7, and the
consequences listed in §7 that follow from deleting a predicate or relaxing a guard. The CTAM-side
claims in §1 (*The CTAM server's view*) were checked against the `ctam` repository itself, not
inferred from the bitcoind client: the `steps` subtraction and its `num_of_commits` assertion, the
`back_to_height >= tip_height` rejection, the target being read from `prev_height` rather than
computed, the `Option<u64>` versus `u64::MAX` encodings, the absence of any height validation on
the REST commit path, and the stack-clearing behaviour of an unlabelled commit.

**Checked against CTAM 0.7.0** (`ctam` at `844f748`, `Cargo.toml` `version = "0.7.0"`): the S0 and
chain formulas and their preimage encodings against `ctam/src/state/identity.rs`; that `/status`
reports `seed_empty_trunk`; that `POST /branches` still takes only a height/hash precondition while
`GET /branches/{key}` reports `parent_trunk_hash`; that `STATE_FORMAT_VERSION` is 6 with the v1–v5
read paths deleted; and that the reset-reproduces-S0 gap is acknowledged upstream (CTAM-0008 §8)
rather than inferred here.

**Not checked:** whether committing genesis has side effects in the import/rebuild path
([`ctam_sync.cpp:181-260`](../../../../../src/node/ctam_sync.cpp)) beyond removing the height-0
skip. Must be established before implementation; does not affect the diagnosis.

**Answered since:** *"whether any persisted state format needs a version bump."* On the CTAM side,
yes and it already happened — `STATE_FORMAT_VERSION` 5 → 6, pre-v6 refused outright, no migration
(CTAM-0008 §5). That bump is CTAM-0008's, not §7's: committing genesis needs no format change,
because CTAM will commit whatever heights it is handed (§1). What §7 needs is a **replay**, not a
migration, and 0.7.0 already forces one — so the two rebuilds can be paid for once if §7 lands in
the same cycle.

**Belongs to CTAM, not to this GIP:** the height-density requirement (§1) is currently an unstated
assumption on CTAM's side and should be documented there, or enforced on the commit path.
