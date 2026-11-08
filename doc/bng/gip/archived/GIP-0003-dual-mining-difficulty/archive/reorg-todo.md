# ARCHIVED RECORD — BNG as controller: reorg, tip movement, and CTAM alignment

> **Archived 2026-08-03. Not normative, and not a work list.** Items 1–36 and decisions D1–D7 are
> all closed. This file is kept complete, unlike the stubs beside it, because it is the *acceptance
> record* for the orchestration layer — the per-mechanism argument for why each has its present
> shape. The current statement of that layer is
> [`../architecture/12-orchestration.md`](../architecture/12-orchestration.md); the decisions live
> in [`../rationale/decisions.md`](../rationale/decisions.md); anything still open is in
> [`../STATUS.md`](../STATUS.md).
>
> Two corrections to what follows, so it is not read as current:
> **D6 was reversed on 2026-08-02** — chainwork now prices both dials
> ([`../spec/05-chainwork.md`](../spec/05-chainwork.md)), so every "chainwork remains `nBits`-only"
> statement below is stale, including in the completion record. And item 33's documentation
> truth-up list was superseded by the 2026-08-03 restructure rather than completed as written.

Originally written as a planning doc on 2026-07-27. The numbered list is retained as the design
and acceptance record for the completed orchestration layer: BNG decides the chain, and the CTAM
trunk follows it exactly across connect, disconnect, reorg, epoch boundaries and restart.

Sources this consolidates: [`reorg-n-ctam-orchestration.md`](reorg-n-ctam-orchestration.md) (the
design record, still `Status: not implemented` in its header though parts have since landed),
[`plan.md`](../rationale/decisions.md) §5, [`tests/README.md`](../tests/README.md), the five use cases in
[`doc/ctam/orchestration/`](../../../../ctam/orchestration/README.md), and the gap table in
[`doc/ctam/integration.md`](../../../../ctam/integration.md).

Reviewed against the CTAM `0.4.0..0.5.0` code, API reference, changelog, and implemented
CTAM-0004/0005/0006 proposals on 2026-07-27.

## Completion record — 2026-07-28

The BNG-side implementation is complete:

- **Consensus (36):** memory retargets are exactly `{-1, 0, +1}`, including the `/4`, `/2`,
  `2×` and `4×` boundary cases; contextual validation enforces both dials.
- **CTAM 0.5 client (1–7, 9, 35):** branch create/list/get/clone/delete/rewind, `clone_from`,
  the complete live status and backing-size DTOs, usable runway and historical sizes, admin
  reset/state/save/load, stable RFC 7807 problem codes, full-width `u64` identifiers, paired
  trunk-generation preconditions and a process-local shared client are implemented.
- **Stateful validation (8, 10–11):** validation is branch-only and never resizes or commits.
  Retained lineages validate ordered header batches; stale lineages are detected and rebuilt from
  known ancestry. A generation mutex closes the verify/commit race.
- **Tip movement and reorg (12–25):** production has an alignment barrier; tip changes cancel and
  drain active mining jobs; resize happens before mining; disconnects use mixed-size rewind;
  reorgs use one replacement pivot plus one ordinary commit per later adopted block; deep history
  exhaustion resets and replays in ordered, runway-preserving segments; failed or rejected
  commits mark derived state dirty and trigger active-tip repair. The implementation derives a
  callback batch's transition shape from the old CTAM checkpoint and the final active BNG tip,
  instead of maintaining the explicit queue proposed in item 12; this preserves the same
  off-`cs_main`, final-tip and atomic-pivot invariants.
- **Chain selection and harness (26, 28–30):** chainwork remains `nBits`-only and is asserted by a
  unit test; test helpers use the production orchestrator; regtest addressing and per-node CTAM
  daemon allocation are in place.
- **Verification (31–32):** deterministic unit and functional coverage spans parity/carry,
  memory-step limits, invalid contextual fields, fresh and split header sync, persistence lag,
  resize rewind/reconsider, deep reset/replay, independent daemons and a real competing-fork
  pivot. CTAM wire-invariant cases that can only be manufactured below BNG remain CTAM's protocol
  test responsibility; BNG consumes their typed failures and repairs or fails closed as specified.

`POST /admin/state/load` is fully exposed by the client for a pre-baked snapshot trunk (item 27).
Pairing and distributing that CTAM state directory with an assumeutxo snapshot is deployment
configuration, not derivable from the UTXO snapshot alone. A single daemon still intentionally
tracks only the active snapshot chainstate; simultaneous BACKGROUND validation would require a
second independent CTAM state machine and remains an unsupported topology, as the original item
already specified.

The detailed numbered sections below describe why each mechanism has its present shape. Statements
written in the planning tense describe the pre-implementation baseline, not the current tree.

Companion: [`trunk-write-discipline.md`](../architecture/11-write-discipline.md) (2026-07-28) states the rule
this list assumes — the trunk is written only by committed tip movement, never by validation — and
carries its own `W1`–`W10` list for the cleanup that rule implies.

Historical ordering rule: **items 1–6 gated almost everything else.** They landed first so every
rewind-shaped path now speaks the CTAM 0.5 protocol.

## CTAM 0.5.0 changes that alter this plan

- Rewind crosses grow, shrink, and alternating context-size transitions. The client must assert
  `tip_context_size` and `back_to_context_size`; the successful branch reports its historical
  `context_size`.
- `/status.rewind_usable_depth` and oldest-checkpoint fields are the live planning surface.
  A resize is no longer a runway boundary, though `max_backing_drift_bits` may evict old entries.
- A mutated rewind branch can commit a replacement reorg tip when supplied with
  `bng_height` + `bng_block_hash`; missing metadata is `409 reorg-metadata-required`.
- Existing branches retain their own context size and effective view across live resize.
  Resize returns `409 mining-job-running` while a worker is active.
- Branch release, paired tip preconditions, stable problem `code` fields, explicit orphan state,
  pending resize transitions, and backing/runway observability are now available to BNG.

## What already works — do not rebuild

- `CtamRestClient` transport, `/status`, `/crypto/cta_sha256`, `/mining`, checkpointed
  `CommitBranch`, `AdminReset`, `AdminResizeContext`, `EnsureContextSize`, `ReplayAndCommitRun`.
- `EnsureCtamAlignedTo()` ([`ctam_sync.cpp:80`](../../../../../src/node/ctam_sync.cpp)) — the
  diagnose-and-act reconciler, called from [`init.cpp:2006`](../../../../../src/init.cpp) outside
  `cs_main`. OUC-003 is the one use case that is largely built.
- Tip-movement hooks exist as a `CValidationInterface` implementation
  (`CtamChainNotifications::BlockConnected` / `BlockDisconnected`,
  [`ctam_sync.cpp:215`](../../../../../src/node/ctam_sync.cpp)) — **not** inline in
  `ConnectTip`/`DisconnectTip` as the design record proposed. D3 decided it stays;
  [`trunk-write-discipline.md`](../architecture/11-write-discipline.md) says why.
- `GetCtamTrunkMutex()` serializes trunk mutation across mine / connect / disconnect / reconcile.

## Decisions

All resolved. Nothing in this list is gated on a pending decision.

### Resolved 2026-07-28

- **D3 — the trunk is written only by committed tip movement; the async hook stays.** Recorded in
  [`trunk-write-discipline.md`](../architecture/11-write-discipline.md) and [`plan.md` §5.7](../rationale/decisions.md). The
  inline `ConnectTip`/`DisconnectTip` shape is withdrawn: it puts a blocking REST round-trip under
  `cs_main` once per connected block, and makes a daemon hiccup a candidate reason to fail block
  connection. `CtamChainNotifications` remains the only steady-state writer. But the question's
  premise dissolves anyway once verification stops reading the trunk — capture the transition
  *shape* where it is known and apply it off-lock, let block *production* wait at an explicit
  barrier, and let no verification path wait at all. The companion doc carries the deletions this
  implies (`EnsureContextSize` and `RequireCtamTrunkState` inside `VerifyHeader`) and a separate
  `W1`–`W10` work list. Unblocks items 12–16, and narrows 8 and 10.
- **D1 — decreasing `nMajorWorkCtxSize`: BNG makes the call, CTAM owns the release.** Recorded in
  [`plan.md` §5.4](../rationale/decisions.md). BNG's entire responsibility is to make the call, proactively, at the
  memory-week boundary — the same `POST /admin/context-size` / `EnsureContextSize` path as growth,
  before the epoch's first block is hashed. Up and down are one code path. Shrink is a soft
  release: the logical limit drops immediately, physical memory returns later on CTAM's schedule
  (journal eviction, branch deletion, commit cleanup, reset). BNG never waits on, polls, or asserts
  on reclamation — `backing_context_size` above the live size is the contract working, not a leak.
  The floor is absolute: never below 27, a would-be step under it carries 27 forward, that memory
  week adjusts nothing, and the boundary is not handed to the energy dial. Unblocks item 22 and
  reorg tests 3 and 4.
- **D2 — a tip change kills the mining job; BNG cancels, always.** Recorded in
  [`plan.md` §5.5](../rationale/decisions.md). Mining runs on a branch, resize acts on the trunk, and CTAM fails the
  overlap closed with `409 mining-job-running` — but the overlap is never a dilemma. BNG needs a
  resize only when the next block's difficulty changed, which only happens when the tip moved, so
  a job blocking a resize is a job whose tip is already gone. Ordinary miner rule, no
  epoch-specific case: tip moves → stop the job, take the new tip, set the difficulty it implies,
  start a fresh job. Same whether the tip moved because a peer's block arrived or because the
  chain crossed an epoch boundary. Nothing to wait for, no work worth preserving. Also settles
  resize authority: the tip-movement / template-build path resizes; the mining call never resizes
  implicitly. Unblocks items 21 and 24.
- **D4 — a job is cancelled, running, or a bug; there is no fourth state.** Recorded in
  [`plan.md` §5.5](../rationale/decisions.md). The first half was never contested: always send paired
  `expect_height` / `expect_block_hash` on trunk-derived work and act on the typed `code` rather
  than a collapsed boolean. **Read those two fields carefully** — they do not describe the block
  being produced, which is unknowable at request time. They assert the *trunk's committed
  checkpoint*, the `bng_height` / `bng_block_hash` pair from `/status`; a mismatch is
  `409 tip-mismatch` and an unlabelled trunk is `409` too. See item 35 on the naming. The second half — "how BNG surfaces a job made stale after creation" —
  dissolves. Tip moved → cancel (D2). Running and progressing → let it finish; do not start a
  second job, do not disturb it, and do not restart for a better template. Unresponsive, or never
  reaching a terminal status → fail loudly with the CTAM diagnostic, because that is a backend
  fault with a trail in the daemon's logs. A zombie job is a bug to fix, not a condition to
  recover from gracefully; designing a soft path around it would hide the fault. Unblocks items 8
  and 17.
- **D5 — energy gating: week-gated.** Recorded in [`plan.md` §5.1](../rationale/decisions.md). Neither dial
  retargets continuously: each retarget-period boundary adjusts exactly one dial, picked by the
  parity of the week the parent's MTP falls in (odd → `nBits`, even → `nMajorWorkCtxSize`); every
  other block carries both values forward from the parent. `src/pow.cpp` already implements it —
  `GetNextWorkRequired` short-circuits through the whole memory week (ahead of the min-difficulty
  branch, so that exception is energy-week-only) and `GetNextCtamMajor` short-circuits through the
  whole energy week. Retarget tests are unblocked; the reorg scenarios that turn on parity
  (tests 1 and 7) assume this rule.
- **D6 — chainwork prices both dials. REVERSED 2026-08-02.** The original decision ("chainwork
  stays `nBits`-only") was reversed; see [`plan.md` §5.2](../rationale/decisions.md) for why the double-counting
  argument behind it does not hold, and
  [fast-forward-vs-rewind-of-ctam-overlay.md §7](../analysis/ctam-overlay-reachability.md) for the
  formula. `GetBlockProof` ([`chain.cpp`](../../../../../src/chain.cpp)) now returns
  `attempts << (nMajorWorkCtxSize − 27)`. What still holds: chain selection never consults CTAM —
  the memory factor comes from the header field, and `FindMostWorkChain` still compares
  `nChainWork` only (item 26). Reorg test 6, which asserted the `nBits`-only rule directly, is
  invalidated and must be rewritten to assert the doubling instead.
- **D7 — memory step range is `{-1, 0, +1}`.** Recorded in
  [`plan.md` §5.3](../rationale/decisions.md). Use the KISS controller from
  [`model/02-convergence.ipynb`](../analysis/model/02-convergence.ipynb): keep the existing timing thresholds,
  dead zone, cadence, and floor, but cap a memory retarget at one exponent step in either
  direction. A transition therefore changes per-attempt memory cost by at most 2×. The `-1`
  transition it permits is orchestrated by D1 above.

---

## Phase 0 — completed consensus correction

36. **Narrow `GetNextCtamMajor` to `{-1, 0, +1}` — done.** D7 /
    [`plan.md` §5.3](../rationale/decisions.md) decided the KISS step range on 2026-07-28, and
    [`plan.md` §2](../rationale/decisions.md) documents it as
    `delta = clamp(trunc(-log2 r), -1, +1)`. The pre-implementation four-branch staircase was:

    ```cpp
    if      (actual_timespan <= params.nPowTargetTimespan / 4) delta = 2;
    else if (actual_timespan <= params.nPowTargetTimespan / 2) delta = 1;
    else if (actual_timespan >= params.nPowTargetTimespan * 4) delta = -2;
    else if (actual_timespan >= params.nPowTargetTimespan * 2) delta = -1;
    ```

    The outer `±2` branches are now gone: `/4` and `4×` produce `±1`, the floor still wins,
    `pow_tests` pins every exact threshold, and `feature_dual_pow.py` requires the two memory
    boundaries to land at exactly `27 -> 28 -> 29`.

---

## Phase A — CTAM 0.5.0 client port — complete

1. **Three-call branch rewind — done.** `CtamRestClient::Rewind()` now performs
   `POST /branches` → `POST /branches/{key}/rewind` with tip/target height, hash and context-size
   assertions → metadata-free `POST /branches/{key}/commit`. It parses `overlay_entries`,
   historical `context_size` and `rewind_depth`; the retired `admin/trunk/rewind` route and its
   retired response fields are gone.

2. **Complete branch lifecycle surface — done.** The client exposes create, list, get, clone,
   single/all delete and rewind. Branch DTOs include the 0.5 logical size, orphan state, overlay
   count, seed and rewind-presence fields.

3. **`clone_from` lineage — done.** `PostCtaSha256Message()` accepts and serializes
   `clone_from`, alongside paired trunk-tip preconditions.

4. **Live runway, backing and historical-size observability — done.** `/status` parses raw and
   usable rewind depths, oldest usable height/hash/context size, pending resizes, logical,
   backing and required-backing sizes, resize metadata, persisted checkpoint and
   `state_in_sync`. `GET /admin/state` remains the separate persisted-state diagnostic. Rewind
   planning uses the live usable depth and deep jumps retain reset+ordered-replay fallback.

5. **Persistence and reset administration — done.** The client implements
   `GET /admin/state`, `POST /admin/state/save` and `POST /admin/state/load`, including checkpoint
   preconditions, context-size changes and `last_save_error`. Reset now follows the 0.5 contract:
   it always sends null BNG metadata, supports `persist`, and parses `persisted` plus
   `state_in_sync`; reset-and-replay persists the empty base before replay starts.

6. **Typed interlock/error handling — done.** HTTP failures retain status and stable RFC 7807
   `code`; transport failures remain distinct. Rewind branch creation is non-destructive, while
   the pure-pop/replacement commit and resize surfaces propagate typed
   `mining-job-running` conflicts. Only idempotent GET requests may be retried after a failed
   reused connection.

Focused mock-daemon tests in `src/test/bng/ctam_miner_tests.cpp` pin the full route inventory and
wire payloads, mixed-size rewind, persistence/reset/resize DTOs, full-width unsigned identifiers,
and stable problem-code propagation.

## Phase B — one client per node, and a lock discipline that survives it — complete

7. **One backend/client per node — done.** `NodeContext` owns a single
   `CtamMiningBackend`, attaches it to each `ChainstateManager`, and passes the same client to
   startup/tip synchronization and RPC mining. Header validation retrieves that backend from its
   chainstate manager; it no longer constructs a REST client for every header.

8. **Race-safe verification without lock inversion — done.** Validation keeps the deliberate
   `cs_main` → verification-generation-mutex ordering and never takes `GetCtamTrunkMutex()`.
   Every trunk-derived branch/hash request sends the observed paired `expect_height` /
   `expect_block_hash`. A typed `409 tip-mismatch` invalidates retained lineages and causes one
   explicit rebuild from fresh status; a second mismatch is returned as `TRUNK_MOVED`. Focused
   tests pin both recovery and the bounded retry.

9. **Typed validation failures — done.** `VerifyHeader` distinguishes `INVALID_HEADER`,
   `BRANCH_STATE_MISMATCH`, `TRUNK_MOVED`, and `BACKEND_UNAVAILABLE`, retaining stable RFC 7807
   problem codes. `ContextualCheckBlockHeader` maps only a bad digest to permanent
   `BLOCK_INVALID_HEADER`; daemon/state/race failures use `BlockValidationState::Error`, so a
   transient inability to evaluate a header is not cached as consensus invalidity.

## Phase C — the stateful verifier (OUC-001), the missing half of validation — complete

10. **Verify off the tip without trunk writes — done.** `VerifyHeader` creates a branch with
    paired tip preconditions, rewinds it to the requested parent with both tip/target context-size
    assertions, validates every echoed rewind identity field, and hashes with `clone_from`.
    Historical base work is explicitly released. The validation path has no resize, reset or
    commit call and never requires the trunk itself to equal the candidate's parent.

11. **Ordered-run verification on one lineage — done.** Successful header work is retained under
    the header identity; the next header validates that branch is live and non-orphaned, then
    chains it through `clone_from` with `keep_branch: true`. Missing/stale retained work is rebuilt
    oldest-first from known BNG ancestry when possible. Trunk generation changes invalidate the
    ephemeral registry. Focused mock-daemon tests pin an off-tip mixed-size rewind, fail-closed
    rewind response validation, a two-header retained lineage, explicit base release, and the
    absence of every forbidden validation mutation.

## Phase D — tip movement and reorg (the ActivateBestChain path) — complete

The Core sequence is `ActivateBestChain()` → `FindMostWorkChain()` → `ActivateBestChainStep()` →
`DisconnectTip()` × N, `ConnectTip()` × M, `MaybeUpdateMempoolForReorg()`
([`validation.cpp:3443`, `:3244`, `:3321`, `:3029`, `:3140`, `:325`](../../../../../src/validation.cpp)).
CTAM mirrors the selected transition off-lock on the validation-interface worker. A reorg uses one
CTAM 0.5 replacement commit for the disconnected suffix plus first adopted block, then connects
the rest oldest-first with one checkpointed commit per block.

12. **Capture the transition shape; keep the application asynchronous (D3) — done.** The
    validation-interface worker remains the sole steady-state writer, so no CTAM I/O runs under
    `cs_main`. Instead of adding a second explicit queue, the first queued disconnect callback
    compares CTAM's old checkpoint with BNG's already-settled active tip, derives the fork,
    disconnected suffix and first adopted block, and repairs the whole transition. Later queued
    callbacks are ancestry-checked idempotent no-ops. This is the accepted equivalent of the
    originally proposed capture queue.

13. **Close the lag window before anything that requires trunk == tip — done.** Every
    `generate*` block and `getblocktemplate` template build first drains validation-interface
    callbacks, then runs the blocking `EnsureProducerReady()` reconcile off `cs_main`. Failure is
    surfaced as an RPC internal error. `SolveHeader` retains its own alignment check as the final
    race-closing preflight before a mining job starts.

14. **Use CTAM 0.5.0's replacement commit for the reorg pivot — done.** One retained branch is
    cloned from the observed trunk, rewound across the disconnected suffix, replayed with the
    first adopted block, and committed with replacement height/hash metadata. Every echoed rewind
    identity field is checked and replay carries paired observed-trunk preconditions. Later
    adopted blocks remain ordinary one-block commits:

    > **One replacement commit consumes the disconnect run plus the first adopted block. Every
    > subsequent adopted block is an ordinary one-block commit.**

    Genesis, exhausted runway and a context-size-changing pivot use the general reconciler. Any
    partial failure marks the trunk dirty, leaves BNG authoritative, and is repaired from the
    active tip rather than compounded.

15. **`DisconnectTip`: exactly one rewind operand per disconnected block — done.** Ordinary
    disconnects assert both historical context sizes and rewind one commit. Height 1 uses a
    durable reset because CTAM height zero is the null-metadata state. Reorg pivots preserve this
    operand discipline above the fork.

16. **`InvalidateBlock` / `reconsiderblock` deep operational rewind — done.**
    `EnsureCtamAlignedTo()` compares the required distance with `rewind_usable_depth`; an
    unavailable common checkpoint goes directly to durable reset plus oldest-first segmented
    replay. Functional coverage invalidates past the retained runway and then reconsiders across
    resize boundaries.

17. **Repair failed commit-on-connect while the node remains live — done.** Every asynchronous
    mutation failure sets `m_dirty`; `UpdatedBlockTip` and the producer barrier lazily reconcile
    to the active tip. The original typed `CtamRestError` diagnostic is logged before repair, and
    an unavailable daemon makes the producer RPC fail loudly.

18. **Repair a mined winner that never becomes active — done.** `BlockChecked` repairs rejected
    bodies. The producer barrier also covers an otherwise invisible unsubmitted winner: the
    functional test mines with `generateblock submit=false`, proves CTAM is one block ahead, then
    proves `getblocktemplate` restores the active BNG checkpoint before returning.

19. **Mempool non-interaction and ordering — done.** CTAM contains no transaction state, so
    `MaybeUpdateMempoolForReorg` makes no CTAM call. Its synchronous repair may finish before the
    asynchronous trunk writer; the producer barrier is the sole coupling and guarantees a
    template never intentionally crosses that gap.

## Phase E — epoch boundaries and context resize (OUC-005) — complete

20. **Never bulk-resize before a multi-epoch replay — done.** `ReplayAndCommitRun()` segments at
    every context-size change and applies each resize immediately before that segment's first
    checkpoint. After every segment it verifies the exact height/hash, historical size,
    persistence state and zero pending transitions. Unit coverage pins `27 → 28 → 27 → 28`
    request and checkpoint order; functional reset/replay crosses the same forward shrink/regrow
    history.

21. **Cancel on every tip change (D2) — done.** Synchronous `ActiveTipChange` increments the
    mining generation without doing REST I/O. The active worker observes that generation,
    submits `POST /mining/{job_id}/stop`, polls to a terminal state when necessary, and releases
    its guard before the tip applier or producer barrier continues. A focused concurrent mock
    test proves the stop call occurs and no stale winner is committed. Resize does not retry
    `mining-job-running`; reaching that response remains a loud orchestration failure.

22. **Retarget → resize → checkpoint, shrink included — done.** The producer barrier computes
    `GetNextCtamMajor()` from a stable active tip, drains its queued tip movement, reconciles CTAM,
    and calls `POST /admin/context-size` before building the child template. It accepts at most
    one already-prepared transition for the same required size and refuses to stack or replace
    unattached transitions. `SolveHeader` no longer aligns or resizes: it checks the template
    parent and prepared trunk, mines on the new-size branch, then requires the winning checkpoint
    to consume `pending_context_resizes`. Shrink only checks the logical size; retained backing is
    deliberately allowed to remain larger.

23. **Mixed-size rewind across epoch boundaries — done.** Rewind supplies BNG-derived tip and
    target context assertions and validates the returned historical size and identity metadata.
    The advertised `rewind_usable_depth`, not a resize boundary, decides whether rewind is
    possible; unavailable history falls back to durable reset plus ordered replay. Functional
    coverage now crosses grow, forward shrink, regrow, repeated invalidate/reconsider, deep
    reset/replay, and a bitcoind restart while a persisted resize remains pending against its
    parent checkpoint.

## Phase F — fast-forward (OUC-002) — complete

24. **Segmented fast-forward instead of branch/commit per block — done.**
    `ReplayAndCommitRun()` chains retained branches with `clone_from` and commits only the end of
    each segment. The node supplies an explicit `starts_new_epoch` marker derived from the
    consensus retarget interval, so even a carry-forward boundary terminates the segment; a
    changed context also terminates it and is resized before that segment. Segments are capped at
    **16 blocks**, since one commit is one rewind operand and an unsegmented run leaves you able
    to rewind to *before* it and nowhere inside. The final 16 blocks are committed one-by-one,
    handing the near-tip runway back to ordinary connect granularity.

    16 matched the rewind runway when this was written, so a full set of retained operands spanned
    256 fast-forwarded blocks. **The runway is now 288**
    ([add-block-height-into-header.md](add-block-height-into-header.md) §4.1) and
    `MAX_REPLAY_SEGMENT_BLOCKS` deliberately did not move with it, so the two constants no longer
    coincide: a full set of 16-block segments now spans 4,608 fast-forwarded blocks, and the
    granular tail is 16 blocks of a 288-block window. Whether the tail should instead equal the
    configured depth is §4.4 / Q2, still open — §4.2.3 prices the retained-commit side of it at
    ~1.78 MiB and ~9.7 ms each.

    The cost is granularity: inside a segment there is no rewind target, so a disconnect
    landing mid-segment rewinds the whole 16 and replays the prefix. That is acceptable precisely
    because fast-forward is catch-up work far from the tip, where reorgs do not reach — and it is
    the reason fast-forward must **stop short of the tip and hand over to per-block connect**
    (item 12) rather than segmenting all the way up. Cold-start catch-up is the clear win;
    mid-chain is a judgement call.

    Unit coverage pins the exact checkpoint sequence across a 16-block cap, an unchanged epoch
    boundary, a resize boundary, and the 16-block granular tail. It also asserts that intermediate
    retained branches are released and only one resize is applied in ancestry order.
    Reconciliation plans against `rewind_oldest_height`, not block distance versus operand count:
    if a target lands inside a segment it probes backward by at most 15 blocks, rewinds to the
    nearest retained checkpoint, and replays the segment prefix.

## Phase G — reconciliation and persistence (OUC-003) — complete

25. **Promote `EnsureCtamAlignedTo` from a startup-only call to the general repair entry point —
    done.** Startup calls it after chainstate load and before networking. Runtime dirty connect,
    reorg-pivot, invalid-mined-body and producer-barrier paths converge through
    `RepairActiveTip()` and the same branch-aware reconciler. The complete diagnose/rewind/replay
    or durable-reset/replay sequence remains under the node-wide trunk mutex and outside
    `cs_main`; header collection walks immutable `pprev` links and needs no block data.

26. **Confirm chain selection never consults CTAM — done.** `FindMostWorkChain` still selects the
    reverse end of its `CBlockIndexWorkComparator` candidate set, whose primary key is
    `nChainWork`. `pow_tests` now explicitly gives the higher-memory candidate less
    `nBits`-derived work and asserts that the lower-memory, higher-work candidate wins. Together
    with the equal-`nBits` `GetBlockProof` assertion, this pins both contribution and selection.
    **Both assertions are invalidated by D6's reversal** and must be restated: with the memory
    factor in `GetBlockProof`, equal `nBits` at different context sizes no longer give equal work,
    and the "lower-memory, higher-work candidate wins" case must be rebuilt so the `nBits` gap
    still dominates after the memory shift. The property being pinned — selection reads
    `nChainWork` and never CTAM — is unchanged.

27. **assumeutxo / background chainstate — client mechanism shipped; topology boundary
    documented — done.** `BlockConnected`
    skips `ChainstateRole::BACKGROUND`
    ([`ctam_sync.cpp:221`](../../../../../src/node/ctam_sync.cpp)), and a snapshot jump used to
    have no cheap path to a matching trunk. It does now: `POST /admin/state/load` exists in 0.5.0
    and names this use case outright — *"backs a hot state-directory swap and assumeutxo-style
    'jump to a pre-baked trunk'"* ([`03-admin.md`](../../../../ctam/api/03-admin.md)). No longer
    future work.
    *Shape:* ship a warmed state dir alongside the snapshot; on load, pass the snapshot's height
    and hash as `expect_height` / `expect_block_hash` so a mismatched pair of artifacts fails
    closed rather than producing a plausible-looking wrong trunk; launch the daemon with
    `--state-load-root` pointing at the snapshot staging directory. The load adopts the stored
    context size, which is the correct behaviour here — the baked trunk's size is the snapshot
    height's `nMajorWorkCtxSize`, not the live one — and it is written through to `--state-path`,
    so a later restart reproduces it.
    BNG now exposes the complete `/admin/state/load` operation, including path and paired
    preconditions. The warmed CTAM directory must be distributed with and selected alongside the
    UTXO snapshot; BNG cannot derive CTA-SHA256 state from the UTXO file. The background
    chainstate remains deliberately skipped: `/load` gives the active snapshot chainstate a
    trunk, but it cannot give simultaneous BACKGROUND re-validation an independent trunk without
    a second daemon. This is the documented unsupported topology, not a silent partial sync.
    Client tests cover the full load response and reject either half of an unpaired checkpoint
    precondition before sending a request.

## Phase H — tests — complete

28. **Collapse the duplicated test orchestrators — done.** `SyncCtamToHeaderChain`
    ([`validation_block_tests.cpp:104`](../../../../../src/test/validation_block_tests.cpp)) and
    `SyncCtamToActiveChain` ([`setup_common.cpp:455`](../../../../../src/test/util/setup_common.cpp))
    are thin callers of production `EnsureCtamAlignedTo`; neither carries its own rewind,
    resize, or replay loop. The obsolete `replay_dumped_headers_to_ctam` commit-every-10-blocks
    model is gone. `validation_block_tests` and `interfaces_tests` exercise both wrappers against
    a real daemon.

29. **Fix the regtest bech32 hrp mismatch — done.** The functional address helpers encode BNG
    regtest addresses with `bngr`, including the deterministic Taproot cache-mining address and
    the shared unspendable/P2WSH constants. A framework unit regression pins the HRP, constant
    prefixes and encode/decode round trip. Cached-chain construction and an ordinary
    `setup_clean_chain = False` test now complete successfully.

30. **Per-node CTAM port allocation in the functional harness — done.** `ctam_port(node_index)`
    occupies its own deterministic port range. Auto-provisioning launches one daemon and state
    directory per node, writes the URL into that node's `bitcoin.conf` so restarts retain it,
    copies warmed CTAM state alongside the cached BNG datadir, and stops the temporary cache
    daemon before node 0 reuses its port. `ctam_mining_flows.py` explicitly opts out as the
    deliberate shared-daemon exception. Both `ctam_node_isolation.py` and a cached two-node
    generic functional test cover distinct ports, processes, state directories and restarts.

31. **Cover the seven reorg scenario classes — done across deterministic layers.** Parent-MTP
    parity, carry-forward, partial periods and `nBits`-only chainwork are pinned in
    `pow_tests.cpp`; deep rewind, resize resync/reconsider and repeated boundary movement are in
    `feature_dual_pow.py`; fresh-daemon header sync, retained cross-branch lineages, node
    isolation, tip divergence and a real competing-fork replacement pivot are in
    `ctam_node_isolation.py`. The orchestrator preserves item 14's operand discipline: the pivot
    consumes one replacement operand and later adopted blocks commit individually.

32. **Consume and cover the negative invariants at the owning layer — done.** BNG tests
    persistence lag, malformed winners, stale trunks, unavailable transport, branch-only
    verification and explicit release/non-mutation. The client preserves HTTP status and stable
    problem codes, retries only idempotent transport failures, and forces ambiguous mutations
    through reconciliation. Protocol-only constructions — metadata-free journal clearing, wrong
    rewind size assertions, dirty rewind without replacement metadata, pending resize conflicts
    and stale paired preconditions — remain in CTAM's own API tests; BNG handles their typed
    results without duplicating the daemon's state machine in mocks.

## Phase I — documentation truth-up (do as each item lands)

33. **Correct the stale sections.** `persistence-n-reconciliation.md` says there is "no REST surface
    for any of it" — CTAM has `GET /admin/state` and `POST /admin/state/save|load`, while 0.5.0
    adds live usable-runway and mixed-size observability.
    `reorg-n-ctam-orchestration.md` still reads `Status: not implemented` although the connect hook,
    `ReplayAndCommitRun` and `EnsureCtamAlignedTo` all exist. This GIP's [`README.md`](README.md)
    still describes the withdrawn two-lane `nMemBits` model rather than the one-PoW / alternating-
    retarget model that [`plan.md`](../rationale/decisions.md) implements.

34. **Update the status lines this work invalidates**: the *Today:* notes in
    [`lifecycle.md`](../../../../ctam/diagrams/lifecycle.md) and its
    [deck](../../../../ctam/diagrams/lifestory/README.md), the gap table in
    [`integration.md`](../../../../ctam/integration.md), and the status column in the
    [orchestration index](../../../../ctam/orchestration/README.md).

35. **Rename the tip preconditions — `expect_height` / `expect_block_hash` read as the wrong
    thing.** They sound like "the block I expect to produce", which at request time cannot be
    known. What they actually assert is the **trunk generation**: the `bng_height` /
    `bng_block_hash` the trunk is currently checkpointed at
    ([`02-auth-errors.md` § Tip preconditions](../../../../ctam/api/02-auth-errors.md)). "Parent"
    is the right mental model only when mining — the same fields ride `POST /branches`,
    `/branches/{key}/cxor` and `/crypto/cta_sha256`, where the trunk generation is what is being
    *read from*, not the parent of anything being produced. Two halves:
    - *BNG side, free to do now:* zero occurrences of `expect_` exist in
      [`ctam_client.cpp`](../../../../../src/crypto/ctam_client.cpp) yet, so the client surface is
      unnamed and costs nothing to get right. Use `expected_trunk_height` /
      `expected_trunk_block_hash`, matching the `RequireCtamTrunkState` vocabulary already in
      [`ctam_miner.cpp`](../../../../../src/node/ctam_miner.cpp), and keep the wire names confined
      to serialization.
    - *CTAM side, upstream:* raise a proposal to rename the wire fields (`expect_trunk_height` /
      `expect_trunk_block_hash`, or `expect_bng_*` to match the `/status` fields they compare
      against). Cosmetic but load-bearing — this is a fail-closed consensus precondition, and a
      name that invites the wrong reading is how it ends up sent with the wrong value or, worse,
      omitted as meaningless.

---

## Critical path, in one line

**1 → 2 → 4 → (10, 15) → 16 → 12/13 → 31.** Everything else parallelises, but no reorg scenario can
pass until the client stops calling a route that no longer exists.

Item **36** sits outside that chain entirely — a consensus rule that already diverges from its
decision, fixable in four lines, with nothing gating it. Do it first regardless.
