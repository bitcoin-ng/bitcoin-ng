# CTAM state orchestration: verify-and-advance, fast-forward, reorg alignment

Feature record, 2026-07-20. **Status: not implemented (design).** Companion to
[harden-ctam-mining.md](harden-ctam-mining.md) (CTAM is mandatory on every path) and the
reorg scenarios in [tests/README.md](tests/README.md), several of which are blocked on the
work described here.

## Summary

The CTAM daemon holds a **trunk** whose committed height/hash must exactly correspond to
the BNG chain prefix a node is extending or verifying (the invariant in
[`ContextualCheckBlockHeader.md`](ContextualCheckBlockHeader.md)). Today the node has all
the **primitives** to move that trunk — replay, checkpointed commit, rewind, reset, resize —
but no production **orchestration** that composes them to keep the trunk aligned as the
active chain advances, disconnects, or reorgs. The only working orchestration lives in test
code, duplicated across two files, and (for the P2P/fast-forward case) inside a functional
test in a test-shaped way.

Consequence: a node that *receives* blocks rather than mining them never advances its trunk,
and desyncs after the first received block. This is the root cause of the generic functional
suite's CTAM failures — a state-synchronization gap, not a hashing/fallback gap.

## What already exists (primitives — do not rebuild)

`CtamRestClient` ([`src/crypto/ctam_client.h:145-183`](../../../../../src/crypto/ctam_client.h))
exposes everything the orchestrator needs:

- `PostCtaSha256Message(..., keep_branch=true)` — replay a header, retain its branch.
- `CommitBranch(branch_key, bng_height, bng_block_hash)` — checkpoint a retained branch as
  the new trunk tip. **One commit per block** — each commit is one rewind operand.
- `Rewind(tip_h, tip_hash, back_to_h, back_to_hash, num_of_commits)`
  ([`src/crypto/ctam_client.cpp:663-698`](../../../../../src/crypto/ctam_client.cpp)) — unwind
  committed branches back to an ancestor. Bounded by the daemon's `rewind_history_depth`
  (default 288 since [add-block-height-into-header.md](add-block-height-into-header.md) §4.1;
  regtest pins 16) — but plan against `rewind_usable_depth` from `/status`, which
  `max_backing_drift_bits` can hold below the configured number. Target must be height ≥ 1
  (genesis boundary is a 409 by contract).
- `AdminReset(context_size)` / `AdminResizeContext` / `EnsureContextSize` — reset-and-replay
  fallback, and non-destructive context resize for the memory-week dial.

**Correction to an earlier claim:** `Rewind` is a production primitive, not test-only. What
is test-only is the logic that *decides when and how far to rewind, replay, or reset*.

## What is missing (orchestration — the gap)

Nothing in production composes the primitives into these operations:

1. **Verify-and-advance on connect.** `VerifyHeader`
   ([`src/node/ctam_miner.cpp:267-289`](../../../../../src/node/ctam_miner.cpp)) replays with
   `keep_branch=false` and **never commits**. It works only when the trunk already sits at the
   candidate's parent (or already at the candidate itself, via the shortcut at `:275-277`). It
   is a *tip-only, side-effect-free check*. The only production caller that advances the trunk
   is the mining winner path ([`src/node/ctam_miner.cpp:243`](../../../../../src/node/ctam_miner.cpp)).
   There is **no advance on block connect**: `grep` finds zero CTAM/commit calls in
   `ConnectTip` / `ConnectBlock` / `UpdateTip` / `DisconnectTip`
   ([`src/validation.cpp`](../../../../../src/validation.cpp), tip functions at `:2982`,
   `:3029`, `:3140`).

2. **Fast-forward (client-side replay-and-commit of a run of headers).** Exists only in
   [`test/functional/ctam_mining_flows.py:342-361`](../../../../../../test/functional/ctam_mining_flows.py)
   (`fast_forward_node_from_dumped_blocks`), test-shaped and P2P-unaware.

3. **Reorg alignment (rewind to common ancestor + replay the new branch, reset fallback).**
   Exists only in test code, **duplicated**:
   - [`src/test/validation_block_tests.cpp:104-169`](../../../../../src/test/validation_block_tests.cpp)
     — `SyncCtamToHeaderChain`, full block-tree-aware (any branch), `LastCommonAncestor` +
     rewind + replay, reset fallback. **The best blueprint.**
   - [`src/test/util/setup_common.cpp:455-532`](../../../../../src/test/util/setup_common.cpp)
     — `SyncCtamToActiveChain`, active-chain-only, rewind-ahead fast path + reset+replay, and
     (unlike the blueprint) it **resizes per header** as the memory dial evolves (`:520-522`).

## Design

### Layering (the "don't duplicate across core code" constraint)

`crypto/ctam_client.*` is a **chain-agnostic REST client**: it knows headers, difficulty,
and the daemon protocol, but nothing about the block index, `cs_main`, or
`ChainstateManager`. The tree navigation the orchestrator needs (`LastCommonAncestor`,
`LookupBlockIndex`, `ReadBlock`) lives at the node/validation layer. So the work splits
cleanly in two, and neither half should reimplement the other's concern:

| Layer | New surface | Knows about | Replaces |
|---|---|---|---|
| `crypto/ctam_client` | `ReplayAndCommitRun(...)` over a **caller-supplied header list** | headers, difficulty, checkpoints, resize | the replay/commit inner loops copied in both test files |
| `node/ctam_sync` (new) or `node/ctam_miner` | `EnsureCtamAlignedTo(chainman, target)` | block index, ancestors, `cs_main` | `SyncCtamToHeaderChain` + `SyncCtamToActiveChain` |

The client stays free of consensus types; the orchestrator owns all block-tree logic. The two
test helpers then **collapse onto the single production orchestrator** rather than carrying
two divergent copies.

### 1. Client primitive: `ReplayAndCommitRun` (the "fast-forward" core)

A single reusable loop, driven by an explicit sequence of `(header, height, hash)` supplied by
the caller. This is the deduplicated heart of `fast_forward_node_from_dumped_blocks`,
`SyncCtamToHeaderChain`'s `replay_headers`, and `SyncCtamToActiveChain`'s replay loop.

```cpp
// crypto/ctam_client.h — chain-agnostic; caller gathers the run.
struct CtamReplayStep {
    std::span<const unsigned char> work_bytes;   // BuildCtamHeaderMiningWork(header)
    CTAMDifficultyTriple          difficulty;    // BuildCtamDifficulty(header)
    uint64_t                      bng_height;
    std::string                   bng_block_hash;
};

// Resize-per-step, replay keep_branch=true, commit each step. One commit per block.
// Returns final StatusResult. Throws on any daemon mismatch.
StatusResult CtamRestClient::ReplayAndCommitRun(std::span<const CtamReplayStep> run) const;
```

Note it **resizes per step** (the `SyncCtamToActiveChain` behavior at `:520-522`) so the memory
dial can move mid-run — the current `SyncCtamToHeaderChain` blueprint omits this and would
break across a memory retarget; folding both onto this primitive closes that latent gap.

### 2. Node orchestrator: `EnsureCtamAlignedTo`

Promotes `SyncCtamToHeaderChain` verbatim in behavior, into shared node code. Handles any
block-tree target (active tip or a branch), picks rewind vs reset, then delegates the replay to
`ReplayAndCommitRun`.

```text
EnsureCtamAlignedTo(chainman, target):            # target: const CBlockIndex*
    status = client.Status()
    if status already at target: return           # exact match, incl. genesis null-metadata
    ancestor = LastCommonAncestor(lookup(status.bng_block_hash), target)
    if ancestor and ancestor.height >= 1 and within retained rewind depth:
        try:
            if ancestor != ctam_tip: client.Rewind(... -> ancestor ...)
            client.ReplayAndCommitRun(headers (ancestor, target])
            if status now == target: return
        except: log, fall through
    client.AdminReset(default_ctx)                 # deep/unknown divergence or genesis
    client.ReplayAndCommitRun(headers (genesis, target])
    assert status == target
```

### 3. Wiring: event-driven advance, lazy reconcile only when cold

Two distinct call sites, chosen to keep steady state O(1) and never run O(height) work under
`cs_main`:

- **Steady state — advance on tip movement (O(1) per block).** In `ConnectTip`, after the
  block is accepted as the new active tip, commit *that one block's* branch to the trunk. In
  `DisconnectTip`, rewind *one* commit. A receiving node then tracks the active chain
  block-by-block with no reconciliation and no desync — structurally fixing the receiver bug.
  This is the natural home Bitcoin already uses to serialize chainstate mutation.
- **Cold / divergent — reconcile via `EnsureCtamAlignedTo`.** Bootstrap against a cached chain,
  a reorg deeper than retained rewind history, or any detected trunk-vs-tip mismatch. This is
  the O(height)-worst-case path and **must not execute while holding `cs_main`**:
  `ContextualCheckBlockHeader` already performs REST work under `cs_main`
  ([`src/validation.cpp:4218`](../../../../../src/validation.cpp), `EXCLUSIVE_LOCKS_REQUIRED(::cs_main)`),
  so the reconcile must be arranged outside that lock (e.g. before mining, at startup, or on a
  validation-interface tip signal), not pasted into the header check.

### On "VerifyAndCommit"

Verification and commit must stay **separate at the header-check layer**.
`ContextualCheckBlockHeader` validates headers that may sit on branches that never become
active; committing there would mutate shared trunk state for a block that may be discarded.
So: **verify with `keep_branch=false` at header check (unchanged); commit only when the block
becomes the active tip (`ConnectTip`) or is a mined winner.** A combined "verify-and-advance"
helper is correct *only* in those definitely-extending contexts — it is `VerifyHeader` at the
parent followed by the connect-time commit, not a commit inside consensus header validation.

## Correctness invariants to preserve

- **One checkpointed commit per block** — rewind operands depend on it (do not batch commits;
  the unused `replay_dumped_headers_to_ctam` "commit every 10 blocks" model at
  [`ctam_mining_flows.py:317-340`](../../../../../../test/functional/ctam_mining_flows.py) is
  obsolete and should be deleted, not promoted).
- **Resize per header** when `nMajorWorkCtxSize` changes along the replayed run.
- **Genesis boundary**: never rewind to height 0 — reset instead; height-0 target is the
  reset null-metadata state.
- **Rewind is bounded** (`rewind_history_depth`, default 288, regtest 16): every rewind path
  needs the reset+replay fallback. Two days of runway does not remove the fallback, it only makes
  it rare — and `rewind_usable_depth`, not the configured depth, is what a plan may assume.
- **Commit-before-body-validation**: mining commits the winner before full block-body checks
  ([`src/node/ctam_miner.cpp:243`](../../../../../src/node/ctam_miner.cpp)); a later body
  rejection leaves the trunk ahead and must be repaired by the `DisconnectTip` rewind path.
- **Node-scoped single client + mutex**: backends currently construct fresh `CtamRestClient`s
  per call; trunk-mutating orchestration must serialize through one node-scoped client so
  concurrent connect/mine/verify cannot interleave requests on the daemon.

## Deliverables

1. `CtamRestClient::ReplayAndCommitRun` (+ `CtamReplayStep`) — the deduplicated replay/commit/
   resize primitive.
2. `node/ctam_sync.{h,cpp}` (or extend `node/ctam_miner`) — `EnsureCtamAlignedTo(chainman, target)`
   promoting `SyncCtamToHeaderChain`, plus the node-scoped client/mutex.
3. `ConnectTip` / `DisconnectTip` hooks — O(1) commit / rewind on tip movement.
4. Out-of-`cs_main` reconcile trigger for cold/divergent state (startup + tip signal).
5. **Collapse the duplicates**: rewrite `SyncCtamToHeaderChain` and `SyncCtamToActiveChain` as
   thin callers of the shared orchestrator; delete `replay_dumped_headers_to_ctam`; keep the
   functional fast-forward helper only if still needed for the shared-daemon exception.

## Unblocks

- The receiver-desync failures in the generic functional suite (no per-block Python workaround
  needed — [tests/README.md](tests/README.md)).
- Reorg scenarios [02](tests/02-reorg-deep-rewind-test.md),
  [03](tests/03-reorg-ctam-resync-test.md), [04](tests/04-reorg-tip-flapping-test.md),
  [05](tests/05-reorg-multinode-competing-miners-test.md), which all assume a node that keeps
  its CTAM trunk aligned across `DisconnectTip`/`ConnectTip`.

This record covers moving the trunk while a node runs. The complementary question — what
survives a restart and how the trunk is re-aligned to the persisted BNG chain on load — is
covered in the sibling record
[persistence-n-reconciliation.md](persistence-n-reconciliation.md), which reuses `EnsureCtamAlignedTo`
as a startup reconcile.
