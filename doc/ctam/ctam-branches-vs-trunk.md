# CTAM branches vs. trunk

**Read this before reasoning about anything that verifies CTAM proof-of-work.** Nearly every
"CTAM trunk desync" conclusion in this repo's notes rests on an assumption that is wrong: that
verifying a header requires the *trunk* to sit at that header's parent. It does not. Branches
exist precisely so that it does not.

All line references are to the sibling `ctam` repo unless stated otherwise.

## The rule

> **Commit only to mine a block or to advance the tip. Everything else happens on branches.**

There are exactly two callers entitled to move the trunk:

1. **Mining** — a solved header wins, and its branch is committed at `height+1`.
2. **Advancing the active tip** — a block is connected, and the trunk follows the chain it is
   supposed to mirror.

Everything else — header validation, batch/IBD sync, fork and reorg evaluation, any
speculative or exploratory hashing — runs on a branch and commits nothing. If code that is not
mining and not connecting a block finds itself needing the trunk to be at a particular height,
that code is wrong; it should have forked a branch.

## The model in one paragraph

The **trunk** is the committed chain state: a dense bit array of `2**context_size` cells, plus
`trunk_key` (its generation counter) and the BNG checkpoint (`bng_height`, `bng_block_hash`) that
says which BNG block the trunk corresponds to. A **branch** is *not* a copy of it. A branch is a
sparse overlay — a hash map holding only the cells that **differ** from the trunk — with a
`parent` pointer naming the trunk generation it was forked from. Reads go to the branch first
and **fall back to the trunk** on a miss. Work happens on branches; the trunk is read-only until
somebody explicitly commits. Nothing forces a commit.

## 1. A branch is a sparse overlay, not a snapshot

```rust
// src/state/branch.rs
pub struct BranchState {
    pub key: u64,
    pub parent: u64,                        // trunk generation forked from
    pub states: HashMap<Vec<usize>, bool>,  // ONLY the diffs vs. trunk
    pub cxor_count: usize,                  // drift from trunk, in cxor calls
    pub last_ctx_seed: Option<usize>,       // sliding-window seed carry
}
```

`get_bit()` is branch-with-trunk-fallback, and `set_bit()` *removes* the override when the value
would equal the trunk's:

```rust
pub fn get_bit(&self, trunk: &TrunkState, idx: usize) -> bool {
    if let Some(v) = self.states.get(&vec![idx]) { *v }
    else { trunk.states.get(idx).map_or(false, |b| *b) }   // fallback to trunk
}
```

Consequences that matter:

- A branch costs memory proportional to **what it changed**, not to `2**context_size`. One block's
  worth of work sets a couple of thousand cells against a 27-bit (134M-cell) context.
- Branches are cheap enough to create per-header, per-fork, speculatively, and throw away.
- `cxor()` takes `trunk: &TrunkState` — an **immutable** borrow. Many branches can be live against
  one trunk simultaneously. A branch never mutates the trunk.

## 2. You can compute many hashes on one branch, in sequence

This is the part that dissolves the supposed "one block past the trunk" limit. `cxor` seeds its
sliding window from the branch's own prior seed, falling back to the trunk's only on the first
call:

```rust
// src/state/branch.rs — cxor()
let mut window_val: usize =
    self.last_ctx_seed.unwrap_or(trunk.prev_ctx_seed) & mask;
```

The source comment says it outright: *"prefer prior branch seed when available to preserve
intra-branch continuity across multiple cxor calls."* Successive digests on one branch chain
together exactly the way successive blocks chain on the trunk. `cxor_count` accumulates so you can
see how far a branch has drifted.

So the sequence for validating N headers ahead of the trunk is:

```
fork branch B from trunk
  replay header h+1 on B      → digest, check target
  replay header h+2 on B      → digest, check target     (B now reflects h+1)
  ...
  replay header h+N on B      → digest, check target
discard B                     (commit nothing)
```

The trunk never moves. No block ever needed to be downloaded or connected.

## 3. Branches fork, including from other branches

| Endpoint | Effect |
|---|---|
| `POST /branches` | New empty branch, `parent = current trunk_key` (`machine.rs:750`) |
| `POST /branches/:key/clone` | Deep-copies `states`, `cxor_count`, `last_ctx_seed`; keeps the same `parent` (`machine.rs:771`) |
| `POST /branches/:key/cxor` | Runs cxor on that branch; call repeatedly (`rest/branches.rs:70`) |
| `GET /branches` | Lists all, with `parent_key`, `orphan`, `cxor_count` |
| `POST /branches/:key/commit` | The **only** thing that moves the trunk (`machine.rs:798`) |

`clone` is fork exploration: snapshot the branch at height N, then drive two competing successors
from that same point. That is what a reorg evaluation looks like — evaluate both candidate chains
against the same committed trunk, commit neither until one wins.

`/crypto/cta_sha256` already exposes this directly. Its request DTO (`rest/dto.rs:218`) carries:

```
clone_from:   Option<u64>   // clone this branch; None = fresh branch off trunk
keep_branch:  Option<bool>  // retain it afterwards (default false = auto-clean)
branch_name:  Option<String>
```

and `take_work_branch()` (`rest/crypto.rs:103`) implements exactly that dispatch. **A sequential,
trunk-preserving, N-header replay is already reachable over the existing REST API today** — chain
the calls with `keep_branch: true` and feed each response's `branch_key` into the next call's
`clone_from`. No daemon change is required.

## 4. Commit is explicit, and is the only trunk mutation

```rust
// src/state/machine.rs — commit_branch_with_bng_metadata()
if branch_parent != self.trunk_key {
    return Err("Branch is orphaned; cannot commit".to_string());
}
self.trunk.xor_from_branch(&branch);
self.trunk_key = branch.key;                    // trunk generation advances
self.bng_trunk_metadata = bng_trunk_metadata;   // bng_height / bng_block_hash
// ...pushed onto committed_branch_stack for rewind
```

Commit folds the overlay into the trunk, advances `trunk_key`, promotes `last_ctx_seed` to
`trunk.prev_ctx_seed`, and sets the BNG checkpoint. Uncommitted branches simply never affect
anything.

Per **the rule** above, the commit call sites are meant to be countable on one hand:

| Caller | Commits? | Why |
|---|---|---|
| Mining, on a winning solve | **yes** | `CtamMiningBackend::SolveHeader()` — `CommitBranch(job.branch_key, height+1, hash)` |
| Active tip advancing (`BlockConnected`) | **yes** | the trunk's whole job is to mirror the active chain |
| Header validation / `VerifyHeader` | no | fork a branch, replay, check the target, discard |
| Batch / IBD header sync | no | one branch lineage across the batch |
| Fork & reorg *evaluation* | no | branch per candidate; commit only what gets adopted |
| Any speculative or diagnostic hashing | no | `keep_branch: false` and forget it |

A reorg is the case worth stating explicitly, because it is where the temptation to rewind is
strongest: **evaluating** competing chains is branch work — fork at the common ancestor, replay
each candidate forward on its own branch, compare. The trunk only moves once a winner is
*adopted*, i.e. once the tip actually advances onto it. Rewinding the trunk to score a fork is
the same category error as demanding the trunk be at `pindexPrev` to verify a header.

### Orphaning — the one real constraint

A branch records `parent = trunk_key` at creation. When the trunk advances, every branch forked
from the older generation has `parent != trunk_key` and is reported `orphan: true`. Orphans
**cannot be committed** (above). Nothing blocks `cxor` on an orphan, but doing so is a bug: cxor
reads `machine.trunk`, which is now a different generation, so the overlay is being applied over a
state it was never a diff against. Treat orphan branches as dead — discard and re-fork from the
new trunk.

There is no delete-branch endpoint. Cleanup is `keep_branch: false` (auto-clean), commit
(consumes the branch), or `/admin/reset`. Long-lived retained branches accumulate in
`machine.branches`, so anything that retains branches per header must drop them explicitly by not
retaining them once the digest is checked.

## 5. What this means for bitcoind

`CtamMiningBackend::VerifyHeader()` ([src/node/ctam_miner.cpp:284](../../src/node/ctam_miner.cpp#L284))
does a **single one-shot** `PostCtaSha256Message(..., keep_branch=false)` and, before it, calls
`RequireCtamTrunkState(status, expected_trunk_height, expected_trunk_hash, ...)` — demanding the
trunk sit exactly at `pindexPrev`. That check is an artifact of the one-shot call, not a property
of CTAM. Because the replay always forks a fresh branch off the trunk, it can only ever be correct
one block past the trunk, so the constraint had to be asserted.

The failure this produces is recorded as **B2** in [broken_tests.md](../../broken_tests.md) —
headers-first batch sync dies on the second header of a batch with `CTAM status is missing
bng_height`, and every late joiner, reconnect and fork hits it. B2 is not a CTAM limitation and
not a "trunk desync". It is bitcoind declining to use branches.

### The write side already obeys the rule

Every production commit site in bitcoind is one of the two sanctioned cases:

| Site | Case |
|---|---|
| [ctam_miner.cpp:260](../../src/node/ctam_miner.cpp#L260) — `CommitBranch(job.branch_key, height+1, hash)` in `SolveHeader()` | mining |
| [ctam_sync.cpp:231](../../src/node/ctam_sync.cpp#L231) — `CommitConnectedBlock(pindex)` on `BlockConnected` | tip advance |
| [init.cpp:2006](../../src/init.cpp#L2006) — `EnsureAlignedTo(chainman, ctam_target)` at startup | tip advance (startup repair) |

So the problem is **not** that something commits when it shouldn't. It is that the *read* side
demands a trunk position, which drags the heavy trunk-moving machinery into paths that should
never have needed it.

### The read side does not

`EnsureCtamAlignedTo` ([ctam_sync.cpp:80](../../src/node/ctam_sync.cpp#L80)) exists to force the
trunk somewhere: `Rewind()` to the last common ancestor and `ReplayAndCommitRun()` forward, or on
failure `AdminReset()` plus a **replay-and-commit of every header from genesis**. That is an
enormous amount of trunk mutation, and it is load-bearing today only because `VerifyHeader`
insists on a trunk position it has no business requiring.

The shape of the fix, in terms of what the daemon already offers:

- Verifying a **batch** of headers: one branch lineage carried across the batch (`clone_from` +
  `keep_branch: true` per step), released at the end. The trunk never moves, so
  `RequireCtamTrunkState` drops out of the header path entirely.
- Verifying a header on a **competing fork**: fork a branch at the common ancestor and replay
  forward on it. No rewind to *evaluate* a fork — a rewind only when one is *adopted* and the tip
  moves onto it.
- `EnsureCtamAlignedTo` shrinks back to what its name says: a tip-alignment routine for startup
  and for reorg adoption, not a precondition of validating anything.

Anything that anchors on `bng_height` matching `pindexPrev` during *header* validation is
solving the wrong problem.

## Quick reference

| | Trunk | Branch |
|---|---|---|
| Storage | dense, `2**context_size` cells | sparse hash map of diffs only |
| Reads | authoritative | overlay, falls back to trunk |
| Mutated by | commit only | its own cxor calls |
| Count | exactly one | as many as you like, concurrently |
| Multiple hashes | n/a | yes — `last_ctx_seed` carries continuity |
| Forkable | no | yes (`/clone`, or `clone_from`) |
| Lifetime | persistent | free to discard; never obliged to commit |
| BNG checkpoint | `bng_height`/`bng_block_hash` | none — a branch is not a chain position |
