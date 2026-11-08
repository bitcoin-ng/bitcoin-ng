# OUC-005 — context resize and mixed-size history

GIP-0003 retargets `nMajorWorkCtxSize` on a schedule, and CTAM rejects work whose context-size
difficulty does not match the branch used for hashing. At an epoch boundary BNG must therefore
prepare CTAM at the new size before mining or validating the first block under that difficulty.

CTAM 0.5.0 turns context size into checkpointed state rather than a history boundary. The daemon
side is now specified and implemented; what remains is BNG policy and orchestration.

## The CTAM 0.5.0 model

| Concern | Contract |
|---|---|
| Live logical size | `/status.context_size`; new branches inherit it. |
| Physical storage | `backing_context_size` may exceed the live size while history or branches still reach the suffix. |
| Existing branches | Preserve their own `context_size`, overlay, effective state, and seed across live resize. |
| Prepared resize | Resize leaves the BNG height/hash naming the parent and increments `pending_context_resizes`. |
| Next commit | Must be checkpointed; it consumes pending resize transitions into the child journal entry. |
| Rewind | Traverses grow, shrink, and alternating transitions and returns a branch at the historical size. |
| Mining overlap | Resize returns `409 mining-job-running` until the worker is terminal. |
| Reclamation | Happens only when journal, branches, pending transitions, and live trunk no longer reach the backing. |

This removes the CTAM 0.4.0 hazards in which resize pruned live branch overlays and stopped
rewind at the first size boundary. A surviving branch is no longer silently rewritten into a
different logical view. Branch-backed CXOR, hashing, and mining validate against that branch's
size, which may intentionally differ from the live trunk.

## Prepared checkpoint sequence

For a parent checkpoint `P` at size 27 and child block `C` at size 28:

```text
trunk = P, context_size = 27, pending = 0
    -> POST /admin/context-size {context_size: 28}
trunk still names P, prepared size = 28, pending = 1
    -> hash/mine C on a new size-28 branch
    -> POST /branches/{winner}/commit {height(C), hash(C)}
trunk = C, context_size = 28, pending = 0
```

The commit metadata is mandatory while a transition is pending. It makes the resize part of a
height/hash-addressable parent-to-child journal entry. A restart before the commit preserves the
prepared transition; a restart after it preserves the mixed-size journal.

## Historical branches and rewind

A rewind request must assert:

- the live labelled tip height, hash, and the context size owned by that checkpoint;
- the target height, hash, and its expected context size.

CTAM reconstructs both sizes from pending transitions and retained history. A mismatch is
`409 rewind-history-mismatch` and leaves the branch untouched. A successful response returns the
derived `context_size`, and all later work on that branch must use it.

Resize no longer shortens the runway merely because the size changed. The planning value is
`/status.rewind_usable_depth`, not `min(rewind_depth, blocks since resize)`. The runway can still
shorten when `max_backing_drift_bits` would otherwise pin unbounded physical backing; older
entries are explicitly evicted and deeper requests fail as unavailable history.

## Replay order remains consensus-relevant

Resize is deterministic and prefix-preserving for one transition, but an intermediate shrink
discards live bits that a later grow initializes from `minrndseed.blob`. Therefore a catch-up
path must apply each epoch's size transition in chain order. Jumping straight to the final tip
size can diverge when the skipped range contains shrink then regrow.

`ReplayAndCommitRun()` resizing per step is load-bearing. A fast-forward optimization may carry
one branch across blocks of a constant-size segment, but it must end the segment before a size
change because an existing branch keeps its own size; resizing the live trunk does not resize
that branch.

## Remaining BNG decisions

i. ~~**Resize authority.**~~ **Decided 2026-07-28** — see
   [GIP-0003 `plan.md` §5.5](../../../gip/archived/GIP-0003-dual-mining-difficulty/rationale/decisions.md).
   BNG cancels the job; it never waits. A resize is needed only when the next block's difficulty
   changed, which only happens when the tip moved, so any job blocking a resize is a job whose tip
   is already gone. Ordinary miner rule, no epoch-specific case: tip moves → stop the job, set the
   new difficulty, resize if it changed, start a fresh job. Authority sits with the tip-movement /
   template-build path; the mining call never resizes implicitly.

ii. **Scheduling and locking.** Resize, commit, reset, and alignment serialize for one node.
    The selected ordering must avoid holding `cs_main` over a blocking REST operation and must
    leave the prepared transition attached to exactly the intended child block.

iii. **Stale work preconditions.** Existing branches preserve their view, so resize itself is no
     longer silent corruption. Work created directly from trunk should still send paired
     `expect_height` / `expect_block_hash`; this closes the separate race where a commit changes
     the trunk between BNG reading status and CTAM creating or hashing the work.

iv. **Backing-retention fallback.** Reconciliation must trust
    `/status.rewind_usable_depth`, handle `404 rewind-history-unavailable`, and fall back to reset
    plus ordered replay. Raw journal depth is observability, not a guarantee.

## Constraints worth having on one page

- `context_size` must be >= 27 and < `usize::BITS`; invalid input is `422`.
- Passing the current size is a `200` no-op.
- Grow uses the pinned `minrndseed.blob`, not zero fill.
- Shrink changes the logical limit but retains any physically reachable suffix.
- A resize while mining is active is `409 mining-job-running`.
- A checkpointed commit is required to consume pending transitions.

## See also

- [`tests.md`](tests.md) — BNG integration coverage
- [`../../api/03-admin.md`](../../api/03-admin.md) — status and resize reference
- [`../../api/04-branches.md`](../../api/04-branches.md) — mixed-size branch rewind
- [`../OUC-003-restart-reconciliation/README.md`](../OUC-003-restart-reconciliation/README.md) —
  mixed-size recovery
- [`../OUC-002-branch-fast-forward/README.md`](../OUC-002-branch-fast-forward/README.md) —
  segmentation at a context-size transition
