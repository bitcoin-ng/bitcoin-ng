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

A **rewound** branch is the worst case of this. Its overlay is a set of literal negations of
particular trunk bits, so pruning it to a smaller address space does not degrade it gracefully —
it silently becomes a diff against a state that never existed. Unlike an ordinary work branch,
there is no recomputing it from the caller's own inputs either; the caller never had them. Discard
and rebuild any rewound branch across a resize.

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

iii. **Whether a shrink is lossy for the trunk in a consensus-relevant way — determinism is
     specified, but path-independence is not what it looks like.** The determinism half is
     settled, upstream rather than here: `resize_context` is a pure prefix-preserving function of
     (old trunk, old size, new size). Shrink keeps exactly `[0, 2^M)` and drops the rest; grow
     keeps the old prefix and fills `[2^N, 2^M)` from `minrndseed.blob`, repeated as needed. The
     blob is frozen consensus material — 16 MiB, pinned SHA-256, validated at daemon startup,
     changing it is a hard fork. Two nodes applying the same resize to the same trunk get the same
     bits. (CTAM `doc/RESIZE.md` and `doc/MINING_OWNERSHIP.md`; neither is vendored into
     [`../../api/`](../../api/README.md), which is why it reads as unspecified from here.)

     What is *not* settled, and is the sharper point: **growth is path-independent, shrink is
     not.** The blob divides every power-of-two boundary at or above the floor, so `27 -> 29` in
     one call equals `27 -> 28 -> 29` in two — a node several epochs behind can jump straight to
     the header's `nMajorWorkCtxSize`. A shrink in between breaks that: it discards bits a later
     grow refills from the blob rather than restoring. So a replay that skips intermediate sizes
     and jumps to the final one diverges from a node that applied each epoch in order, whenever
     the skipped range contains a shrink.

     The rule that follows: **replay must apply each epoch's resize in order, not jump to the
     tip's size.** `ReplayAndCommitRun()` resizing per-step is therefore load-bearing, not an
     inefficiency to optimise away, and a bulk `EnsureContextSize()` before a multi-epoch replay
     is a correctness bug rather than a shortcut. Worth a test that shrinks and re-grows.

iv.  **Interaction with rewind history — answered by CTAM 0.4.0.** Operands recorded at a
     different `context_size` are **not** replayable: the rewind path checks every folded entry
     against the live trunk's `context_size` and refuses the whole request with `409`. So an
     epoch boundary does truncate the recovery runway — but loudly, and only for jumps that would
     cross it. The effective depth available to
     [OUC-003](../OUC-003-restart-reconciliation/README.md) is
     `min(rewind_depth, blocks since the last resize)`.

     What is left is a scheduling question rather than a semantic one: a resize immediately after
     a commit leaves the node with zero rewind runway until the next block, so an unclean shutdown
     in that window costs a full reset + replay. Whether that is worth mitigating — by ordering
     the resize relative to the epoch's first commit, or by simply accepting it — is not decided.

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
