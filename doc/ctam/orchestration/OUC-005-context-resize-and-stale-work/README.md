# OUC-005 — context resize and stale work

GIP-0003 retargets `nMajorWorkCtxSize` on a schedule, and the daemon rejects any request whose
`context_size` does not equal the live one. So at every such epoch boundary somebody must call
`POST /admin/context-size` before any hashing can continue.

This is the **second global invalidation axis**, and it is not a variant of the first.
[OUC-004](../OUC-004-trunk-commit-impact/README.md) invalidates by *generation*: the trunk moves
and every branch's base disappears. Resize invalidates by *address space*: the machine changes
shape underneath everything, trunk included. From the caller's side the two look alike — work
that was fine a moment ago is now unusable — but they behave very differently, and the difference
is the reason this use case exists.

## Commit destroys honestly; resize mutates quietly

| | Trunk commit | Context resize |
|---|---|---|
| Scope | all branches | *"all branches and the trunk"* |
| Effect on an existing branch | cleared from the registry — it is gone | **survives, silently altered**: overlays are *"pruned to the resized address space; entries outside the new range are dropped"* |
| Effect on newly exposed state | n/a | filled from repeated copies of the 16 MiB `minrndseed.blob` |
| Concurrency | takes the machine write lock | *"runs synchronously and blocks other operations until the new state is persisted"* |
| How a caller finds out | its branch is missing | **it does not** |

That third-row-down cell is the whole problem. After a commit, a stale branch is *absent* — the
next call against it fails and the caller learns immediately. After a shrink, a stale branch is
*present*, holds a plausible `cxor_count`, answers queries, and no longer means what it meant.
Nothing in the API signals that its contents were edited.

## What this makes unclear

i.   **Who is allowed to resize.** The rules currently disagree by call path:

     - `CtamRestClient::EnsureContextSize()` resizes whenever the live size differs, and
       `ReplayAndCommitRun()` resizes per-step as a run's difficulty demands;
     - but [`impl-branch-managed-mining.md`](../../../bng/gip/implemented/GIP-0004-ctam-rest-mining-interface/impl-branch-managed-mining.md)
       § Step 6 states that *"mining requests must not silently resize CTAM"* and that mining
       resumes only once CTAM reports the required size.

     Both are reasonable in isolation. Together they mean a replay path can resize the machine
     out from under a mining job that was specifically forbidden from doing so itself.

ii.  **How everyone else learns.** Same shape as the staleness question in OUC-004, but harder:
     there, the branch is gone and failure is immediate. Here it survives and the corruption is
     silent, so a signal is *required* rather than merely convenient. `GET /status` reports the
     live `context_size`, so a caller can poll and compare — but that is the caller inferring
     invalidation, not being told, and there is a window between the resize and the next poll.

iii. **Whether a shrink is lossy for the trunk in a consensus-relevant way.** Resize affects the
     trunk too, and shrink drops entries outside the new range. Presumably that is intended —
     context size *is* a difficulty parameter under GIP-0003, so the state is supposed to change
     shape at an epoch boundary. But it means every node must lose exactly the same entries, or
     their trunks diverge and subsequent digests disagree. Whether that determinism is
     guaranteed, and where it is specified, is not written down anywhere I could find. **This is
     the sharpest open question in this use case** — everything else here is an orchestration
     inconvenience, this one would be a consensus split.

iv.  **Interaction with rewind history.** Rewind operands were recorded while the machine had a
     different `context_size`. Whether they remain replayable across a resize boundary is
     unspecified, and [OUC-003](../OUC-003-restart-reconciliation/README.md) depends on rewind
     for restart recovery. If they do not survive, an epoch boundary silently truncates the
     recovery runway.

v.   **Blocking during a long-running job.** Resize blocks all other operations until persisted.
     A mining job is running while an epoch boundary arrives; the resize must wait, or the job
     must yield. Which one is undecided, and the answer determines whether an epoch boundary is a
     mining stall.

## Constraints worth having on one page

- `context_size` must be >= 27 (protocol floor) and < `usize::BITS` (64). Out of range is `422`;
  allocation or persistence failure is `503`.
- Passing the current size is a no-op that still returns `200` — so "resize if needed" can be
  written as an unconditional call, at the cost of a round trip.
- Grow is not free of meaning: newly exposed bits are seeded from `minrndseed.blob`, not zeroed.

## See also

- [`tests.md`](tests.md) — coverage and current status
- [`../../api/03-admin.md`](../../api/03-admin.md) — `POST /admin/context-size` reference
- [`../OUC-004-trunk-commit-impact/README.md`](../OUC-004-trunk-commit-impact/README.md) — the
  other invalidation axis
- [`../OUC-002-branch-fast-forward/README.md`](../OUC-002-branch-fast-forward/README.md) — a
  fast-forward run crossing an epoch boundary is where (i) and (ii) bite first
