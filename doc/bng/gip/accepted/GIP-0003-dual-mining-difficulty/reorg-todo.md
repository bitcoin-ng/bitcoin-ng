# Implemented — BNG as controller: reorg, tip movement, and CTAM alignment

Originally written as a planning doc on 2026-07-27. The numbered list is retained as the design
and acceptance record for the completed orchestration layer: BNG decides the chain, and the CTAM
trunk follows it exactly across connect, disconnect, reorg, epoch boundaries and restart.

Sources this consolidates: [`reorg-n-ctam-orchestration.md`](reorg-n-ctam-orchestration.md) (the
design record, still `Status: not implemented` in its header though parts have since landed),
[`plan.md`](plan.md) §5, [`tests/README.md`](tests/README.md), the five use cases in
[`doc/ctam/orchestration/`](../../../../ctam/orchestration/README.md), and the gap table in
[`doc/ctam/integration.md`](../../../../ctam/integration.md).

Reviewed against the CTAM `0.4.0..0.5.0` code, API reference, changelog, and implemented
CTAM-0004/0005/0006 proposals on 2026-07-27.

## Completion record — 2026-07-28

The BNG-side implementation is complete:

- **Consensus (36):** memory retargets are exactly `{-1, 0, +1}`, including the `/4`, `/2`,
  `2×` and `4×` boundary cases; contextual validation enforces both dials.
- **CTAM 0.5 client (1–7, 9, 35):** branch create/list/get/clone/delete/rewind, `clone_from`,
  usable-runway and historical-size status, admin state/save/load, stable RFC 7807 problem codes,
  paired trunk-generation preconditions and a process-local shared client are implemented.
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

Companion: [`trunk-write-discipline.md`](trunk-write-discipline.md) (2026-07-28) states the rule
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
  [`trunk-write-discipline.md`](trunk-write-discipline.md) says why.
- `GetCtamTrunkMutex()` serializes trunk mutation across mine / connect / disconnect / reconcile.

## Decisions

All resolved. Nothing in this list is gated on a pending decision.

### Resolved 2026-07-28

- **D3 — the trunk is written only by committed tip movement; the async hook stays.** Recorded in
  [`trunk-write-discipline.md`](trunk-write-discipline.md) and [`plan.md` §5.7](plan.md). The
  inline `ConnectTip`/`DisconnectTip` shape is withdrawn: it puts a blocking REST round-trip under
  `cs_main` once per connected block, and makes a daemon hiccup a candidate reason to fail block
  connection. `CtamChainNotifications` remains the only steady-state writer. But the question's
  premise dissolves anyway once verification stops reading the trunk — capture the transition
  *shape* where it is known and apply it off-lock, let block *production* wait at an explicit
  barrier, and let no verification path wait at all. The companion doc carries the deletions this
  implies (`EnsureContextSize` and `RequireCtamTrunkState` inside `VerifyHeader`) and a separate
  `W1`–`W10` work list. Unblocks items 12–16, and narrows 8 and 10.
- **D1 — decreasing `nMajorWorkCtxSize`: BNG makes the call, CTAM owns the release.** Recorded in
  [`plan.md` §5.4](plan.md). BNG's entire responsibility is to make the call, proactively, at the
  memory-week boundary — the same `POST /admin/context-size` / `EnsureContextSize` path as growth,
  before the epoch's first block is hashed. Up and down are one code path. Shrink is a soft
  release: the logical limit drops immediately, physical memory returns later on CTAM's schedule
  (journal eviction, branch deletion, commit cleanup, reset). BNG never waits on, polls, or asserts
  on reclamation — `backing_context_size` above the live size is the contract working, not a leak.
  The floor is absolute: never below 27, a would-be step under it carries 27 forward, that memory
  week adjusts nothing, and the boundary is not handed to the energy dial. Unblocks item 22 and
  reorg tests 3 and 4.
- **D2 — a tip change kills the mining job; BNG cancels, always.** Recorded in
  [`plan.md` §5.5](plan.md). Mining runs on a branch, resize acts on the trunk, and CTAM fails the
  overlap closed with `409 mining-job-running` — but the overlap is never a dilemma. BNG needs a
  resize only when the next block's difficulty changed, which only happens when the tip moved, so
  a job blocking a resize is a job whose tip is already gone. Ordinary miner rule, no
  epoch-specific case: tip moves → stop the job, take the new tip, set the difficulty it implies,
  start a fresh job. Same whether the tip moved because a peer's block arrived or because the
  chain crossed an epoch boundary. Nothing to wait for, no work worth preserving. Also settles
  resize authority: the tip-movement / template-build path resizes; the mining call never resizes
  implicitly. Unblocks items 21 and 24.
- **D4 — a job is cancelled, running, or a bug; there is no fourth state.** Recorded in
  [`plan.md` §5.5](plan.md). The first half was never contested: always send paired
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
- **D5 — energy gating: week-gated.** Recorded in [`plan.md` §5.1](plan.md). Neither dial
  retargets continuously: each retarget-period boundary adjusts exactly one dial, picked by the
  parity of the week the parent's MTP falls in (odd → `nBits`, even → `nMajorWorkCtxSize`); every
  other block carries both values forward from the parent. `src/pow.cpp` already implements it —
  `GetNextWorkRequired` short-circuits through the whole memory week (ahead of the min-difficulty
  branch, so that exception is energy-week-only) and `GetNextCtamMajor` short-circuits through the
  whole energy week. Retarget tests are unblocked; the reorg scenarios that turn on parity
  (tests 1 and 7) assume this rule.
- **D6 — chainwork stays `nBits`-only.** Recorded in [`plan.md` §5.2](plan.md).
  `GetBlockProof` ([`chain.cpp:126`](../../../../../src/chain.cpp)) keeps deriving a block's work
  from `nBits` alone; `nMajorWorkCtxSize` never weights it and no per-block memory term is added.
  A single block carries no information from which memory cost could be approximated — memory is
  priced per epoch instead, in aggregate: a +1 exponent step makes every attempt 2× more
  expensive, network throughput falls by that factor, blocks slow, and the next energy retarget
  reads that from the timing. Unblocks item 26 (assert chain selection never consults CTAM) and
  reorg test 6.
- **D7 — memory step range is `{-1, 0, +1}`.** Recorded in
  [`plan.md` §5.3](plan.md). Use the KISS controller from
  [`model/02-convergence.ipynb`](model/02-convergence.ipynb): keep the existing timing thresholds,
  dead zone, cadence, and floor, but cap a memory retarget at one exponent step in either
  direction. A transition therefore changes per-attempt memory cost by at most 2×. The `-1`
  transition it permits is orchestrated by D1 above.

---

## Phase 0 — completed consensus correction

36. **Narrow `GetNextCtamMajor` to `{-1, 0, +1}` — done.** D7 /
    [`plan.md` §5.3](plan.md) decided the KISS step range on 2026-07-28, and
    [`plan.md` §2](plan.md) documents it as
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

## Phase A — port the client to CTAM 0.5.0 (blocks everything)

1. **Replace `CtamRestClient::Rewind()` with the three-call branch rewind.**
   [`ctam_client.cpp:686`](../../../../../src/crypto/ctam_client.cpp) still posts to the retired
   `admin/trunk/rewind` and parses `applied_entries` / `remaining_rewind_depth`. The replacement is
   `POST /branches` → `POST /branches/{key}/rewind` (asserting tip and target
   height/hash/**context size**) → `POST /branches/{key}/commit` (untouched/no metadata means
   pure pop).
   *Done when:* both callers ([`ctam_sync.cpp:108`](../../../../../src/node/ctam_sync.cpp) and
   `:206`) work against a 0.5.0 daemon, `overlay_entries` / `context_size` / `rewind_depth` are
   parsed instead of the retired fields, and stable `code` values distinguish a stale tip,
   history exhaustion, assertion mismatch, mining overlap, and caller error.

2. **Add the missing branch surface to the client.** `POST /branches`,
   `POST /branches/{key}/rewind`, `POST /branches/{key}/clone`, `GET /branches`,
   `GET /branches/{key}`, `DELETE /branches/{key}`, and `DELETE /branches`. None exist today —
   the client's whole route inventory is `health`,
   `status`, `crypto/cta_sha256`, `branches/{k}/commit`, `admin/reset`, `admin/context-size`,
   `admin/trunk/rewind`, `mining*`.

3. **Add `clone_from` to `PostCtaSha256Message`.** Zero occurrences of `clone_from` in
   `ctam_client.cpp` today, so no caller can carry a branch lineage. This one missing parameter is
   what sits behind the entire "ordered header batch" gap in
   [`integration.md`](../../../../ctam/integration.md).

4. **Expose the live rewind runway and historical sizes.** Extend the existing `/status` parser
   with `rewind_usable_depth`, oldest usable height/hash/context size, raw depth, and
   `pending_context_resizes`. Plan a jump against the usable depth and derive both requested
   checkpoint sizes from BNG ancestry. Add `GET /admin/state` separately for persisted-state
   diagnosis; do not use its on-disk raw depth as the live planning value. Every rewind caller
   keeps a reset+ordered-replay fallback for genuine history exhaustion.

5. **Add `POST /admin/state/save` and `POST /admin/state/load`.** Both shipped in 0.5.0
   ([`03-admin.md`](../../../../ctam/api/03-admin.md)); nothing to decide, and `/load` is what
   item 27 needs. `/load` swaps a persisted checkpoint into the **running** daemon without a
   restart, fails closed (fully decoded and validated before any live field is touched), takes
   optional `expect_height` / `expect_block_hash` preconditions, and adopts the *stored* context
   size — `context_size_changed: true` invalidates in-flight mining work. A non-default `path` is
   honored only under the `--state-load-root` launch flag, which is unset by default (`403`
   otherwise). Needed also for explicit
   operational durability. The old silent `let _ = self.save_state()` bug was fixed before
   0.4.0: commit remains applied, but `/status.state_in_sync` and
   `/admin/state.last_save_error` report a failed best-effort checkpoint. Parse and act on those
   fields rather than documenting the failure as invisible.

6. **Move the mining interlock from rewind to rewind-aware commit, and consume stable codes.**
   Building a rewind branch is safe against a running job; pure-pop or replacement *commit* is
   what returns `409 mining-job-running`. Resize now returns the same code while the worker is
   active. Whatever guarded the old `admin/trunk/rewind` moves down one call.

## Phase B — one client per node, and a lock discipline that survives it

7. **Stop constructing a fresh `CtamRestClient` per header validation.**
   [`validation.cpp:113`](../../../../../src/validation.cpp) builds a whole
   `node::CtamMiningBackend{gArgs}` — and therefore a new REST connection — for *every*
   `CheckCtamProofOfWork` call. Route validation through the node-scoped client that
   [`context.h:93`](../../../../../src/node/context.h) already holds.

8. **Revisit the `VerifyHeader` lock exemption once 7 lands.** It deliberately does not take
   `GetCtamTrunkMutex()` ([`ctam_miner.cpp:286-293`](../../../../../src/node/ctam_miner.cpp)):
   it runs under `cs_main`, and the reconciler takes the mutex and then briefly takes `cs_main` —
   the opposite nesting. Today's cost is a spurious fail-closed rejection when a commit lands
   mid-verify. Send CTAM 0.5.0's paired `expect_height` / `expect_block_hash` on trunk-derived
   work so the race is at least a typed `409 tip-mismatch`, then either invert the reconciler's
   nesting or make the retry/rebuild path explicit and tested. Per D4, send the preconditions
   always, not selectively. Note that item 10 shrinks this item's scope considerably: once
   verification runs on a branch instead of trunk-derived work, most of what races here has no
   trunk dependency left to race against.

9. **Give `CheckCtamProofOfWork` a failure taxonomy.** It collapses every exception into
   `LogWarning` + `return false`, so a daemon timeout, a `422` size mismatch and a genuinely bad
   digest are indistinguishable — and all three reject the block. Parse the RFC 7807 `code`
   field and separate "this header is invalid", "our selected branch/size is wrong", "the trunk
   moved", and "we could not evaluate it".

## Phase C — the stateful verifier (OUC-001), the missing half of validation

10. **Implement verify-off-the-tip, and delete `VerifyHeader`'s `EnsureContextSize`.** Fork with
    tip preconditions, rewind to the header's parent with both checkpoint-size assertions, hash
    with `clone_from` at the returned historical branch size, release the branch, and never
    commit. This is the first time "verify against `[p-k]`" is implementable — before 0.4.0 the
    only way to reach an earlier state was to move the trunk, which validation is not entitled to
    do. The live resize at [`ctam_miner.cpp:299`](../../../../../src/node/ctam_miner.cpp) is that
    old workaround: **verification must never resize** ([`plan.md` §5.6](plan.md)). Branches carry
    their own size, so there is nothing to set — BNG asserts sizes on the rewind and CTAM derives
    them from the journal. `W1` in [`trunk-write-discipline.md`](trunk-write-discipline.md) strips
    the trunk writes out first and can land ahead of this item; `W2` is this item.
    *Covers:* parent behind the trunk, competing side chains, and headers-first batches more than
    one block ahead — the rows currently marked **Missing** in
    [`integration.md`](../../../../ctam/integration.md).

11. **Implement ordered-run verification on one lineage.** Replay oldest-first with
    `keep_branch: true`, chaining each `branch_key` into the next `clone_from`, then release the
    retained work.
    `VerifyHeader` today forks a fresh one-shot branch per call and requires the trunk to *be* the
    header's parent, so a header run becomes N unrelated one-shot branches, none carrying the cursor.
    *Invariant to keep:* **no commit inside `ContextualCheckBlockHeader`.** Headers on branches that
    never become active must not move shared state.

## Phase D — tip movement and reorg (the ActivateBestChain path)

The Core sequence is `ActivateBestChain()` → `FindMostWorkChain()` → `ActivateBestChainStep()` →
`DisconnectTip()` × N, `ConnectTip()` × M, `MaybeUpdateMempoolForReorg()`
([`validation.cpp:3443`, `:3244`, `:3321`, `:3029`, `:3140`, `:325`](../../../../../src/validation.cpp)).
CTAM must mirror the selected chain transition. The existing staged model pure-pops back to the
fork point, then connects forward oldest-first with one checkpointed commit per block. Item 14
decides whether CTAM 0.5.0's replacement commit is used for any part of that transition.

12. **Capture the transition shape; keep the application asynchronous (D3).** Today's
    `BlockConnected` / `BlockDisconnected` callbacks run on the validation-interface background
    thread, *after* the tip has already moved under `cs_main`. That is what makes a blocking REST
    call legal there — but it means the trunk **lags the tip by an unbounded interval**, nothing
    waits for it, and the callbacks arrive as a flat event stream with the reorg's shape already
    discarded. Record the shape (fork point, disconnect list, connect list) into a BNG-owned ordered
    queue where it is known, drain it off-lock. No I/O under the lock; full shape available to the
    applier and to item 14. See `W6` in [`trunk-write-discipline.md`](trunk-write-discipline.md).

13. **Close the lag window before anything that requires trunk == tip.** `SolveHeader` asserts
    `RequireCtamTrunkState(tip)` and throws when the trunk has not caught up
    ([`ctam_miner.cpp:170-172`](../../../../../src/node/ctam_miner.cpp)), so a template built after
    a reorg but before the VI queue drains fails that precondition. Add an explicit barrier — drain
    the queue, or reconcile on demand — at template build and at `getblocktemplate` / `generate*`.

14. **Reorg transition shape — use CTAM 0.5.0's replacement commit. Decided 2026-07-28.**
    `ActivateBestChainStep` disconnects to the fork point and then connects forward, but it can
    return early and be re-entered ([`:3321`–`:3397`](../../../../../src/validation.cpp)), so CTAM
    sees the sequence in slices. The staged shape — pure-pop to the common ancestor, then commit
    forward one block at a time — leaves the trunk parked on the fork point between two
    independent calls, which is the state a partially-applied reorg gets stuck in.

    A mutated rewind branch supplied with `bng_height` + `bng_block_hash` collapses that pair into
    one atomic operation. Use it, with this operand discipline:

    > **One replacement commit consumes the disconnect run plus the first adopted block. Every
    > subsequent adopted block is an ordinary one-block commit.**

    That keeps item 15's invariant intact above the fork — one operand per block, so a later
    single-block disconnect is still a single-operand rewind — while making the actual pivot
    atomic. Do **not** collapse an N-block suffix into one operand; the atomicity worth having is
    at the fork point, not across the whole adopted run. Each re-entered slice that begins with a
    disconnect starts a new replacement commit.

    Missing metadata on a dirty rewind branch is `409 reorg-metadata-required` — a caller bug, not
    a fallback path. Confirm a partially-applied reorg leaves the trunk on a real block of some
    chain and the next slice repairs rather than compounds.

15. **`DisconnectTip`: exactly one rewind operand per disconnected block.** Depends on item 1.
    Height 1 is a reset, not a rewind — the height-zero boundary is the daemon's null-metadata state
    ([`ctam_sync.cpp:200`](../../../../../src/node/ctam_sync.cpp) already encodes this). Send the
    disconnected tip and parent context sizes, and pure-pop an untouched branch without commit
    metadata.

16. **`InvalidateBlock` / `reconsiderblock` (deep operational rewind).**
    [`validation.cpp:3643`](../../../../../src/validation.cpp) disconnects to an arbitrary depth in
    a loop — routinely past the 16-operand runway. This path must detect the overrun and go straight
    to reset + replay rather than issuing N failing rewinds. Blocks reorg test 2.

17. **Define the repair trigger for a failed commit-on-connect.** `CommitConnectedBlock` catches and
    logs, deliberately never failing block connection
    ([`ctam_sync.cpp:175-183`](../../../../../src/node/ctam_sync.cpp)). Correct — CTAM is derived
    state — but the trunk is then silently behind until the *next restart* runs `EnsureAlignedTo`.
    Add a dirty flag plus lazy reconcile so a running node repairs itself. Preserve CTAM problem
    codes in the diagnostic so `tip-mismatch`, persistence lag, and invalid client input do not
    collapse into the same repair reason — D4's line applies here too: repair what is genuinely
    recoverable, and let a dead or unreachable daemon be loud rather than silently retried.

18. **Repair the trunk when a mined winner is later rejected.** Mining commits the winner before
    full body validation ([`ctam_miner.cpp:260`](../../../../../src/node/ctam_miner.cpp)), so a body
    rejection leaves the trunk one block ahead of a block that never connects — and no
    `BlockDisconnected` fires for a block that was never connected. Item 17's reconcile is the
    natural home; make it an explicit test case.

19. **Mempool: state the non-interaction, and the ordering.** CTAM holds no transaction state, so
    `MaybeUpdateMempoolForReorg` needs no CTAM call. But the mempool is repaired *synchronously
    under `cs_main`* while the trunk is repaired *asynchronously*, so a template built from a
    repaired mempool can meet an unrepaired trunk. That is item 13, and it is the only real
    coupling — write it down so it is not rediscovered as a bug.

## Phase E — epoch boundaries and context resize (OUC-005)

20. **Never bulk-resize before a multi-epoch replay.** Growth is path-independent, shrink is not, so
    jumping straight to the tip's `nMajorWorkCtxSize` diverges from a node that stepped through each
    epoch whenever a shrink falls in the skipped range. `ReplayAndCommitRun`'s per-step resize is
    **load-bearing**, not an inefficiency to optimise away. Add a shrink-then-regrow test that pins
    it.

21. **Implement cancel-on-tip-change (D2).** One path handles every tip movement, epoch crossing
    or not: stop the running job (`POST /mining/{job_id}/stop`, then poll `GET /mining/{job_id}`
    to terminal — the stop is cooperative, honored at a 1024-nonce chunk boundary), set the new
    tip's difficulty, resize if `nMajorWorkCtxSize` changed, start a fresh job. The resize belongs
    to that path; the mining call never resizes implicitly
    (`impl-branch-managed-mining.md` § Step 6). A `409 mining-job-running` reaching a resize means
    the cancel was skipped or lost — a bug to fix, not a state to retry around. The one place that
    can produce a 409 with no tip change and nothing to cancel is `VerifyHeader`'s
    `EnsureContextSize`, which should not be resizing at all; item 10 removes it.

22. **Implement the retarget→resize→checkpoint sequence, shrink included.** D1 decided it, so this
    is wiring: where `GetNextCtamMajor()` differs from the live `/status.context_size`, call
    `POST /admin/context-size` before the epoch's first block is hashed — up or down, one path.
    The trunk still names the parent while `pending_context_resizes` is 1; the epoch's first block
    is hashed on a branch at the new size; its checkpointed commit consumes the transition. Two
    things to get right: the transition must attach to exactly the intended child (a misattached
    one corrupts the journal's size reconstruction, and therefore rewind), and verification must
    never consume one — no commit inside `ContextualCheckBlockHeader` (item 11). Nothing here
    waits on reclamation. Unblocks reorg test 3.

23. **Use mixed-size rewind across epoch boundaries.** Supply the tip and target context-size
    assertions derived from BNG ancestry, parse the returned historical branch size, and test
    grow, shrink, alternating transitions, and a restart with pending resize data. A resize no
    longer truncates the runway. Fall back only when `/status.rewind_usable_depth` or a typed
    history error says retained history is unavailable.

## Phase F — fast-forward (OUC-002)

24. **Segmented fast-forward instead of branch/commit per block.** One branch, many replays, one
    commit — but segment at (a) every epoch boundary, because CTAM 0.5.0 branches preserve their
    own logical size and do not change size when the live trunk resizes, and (b) **every 16
    blocks**, since one commit is one rewind operand and an unsegmented run leaves you able to
    rewind to *before* it and nowhere inside. Apply all epoch transitions in order.

    16 matches the rewind runway, so a full set of retained operands spans 256 fast-forwarded
    blocks. The cost is granularity: inside a segment there is no rewind target, so a disconnect
    landing mid-segment rewinds the whole 16 and replays the prefix. That is acceptable precisely
    because fast-forward is catch-up work far from the tip, where reorgs do not reach — and it is
    the reason fast-forward must **stop short of the tip and hand over to per-block connect**
    (item 12) rather than segmenting all the way up. Cold-start catch-up is the clear win;
    mid-chain is a judgement call.

## Phase G — reconciliation and persistence (OUC-003)

25. **Promote `EnsureCtamAlignedTo` from a startup-only call to the general repair entry point** —
    used by items 16, 17 and 18, and callable while the node runs. It is already `!cs_main` and
    branch-aware (it walks to genesis via `pprev`, not via the active chain), so this is wiring plus
    a re-entrancy review, not a rewrite.

26. **Confirm chain selection never consults CTAM.** `FindMostWorkChain` stays `nBits`-only —
    decided, D6 above. Assert it in a test rather than leaving it as an absence.

27. **assumeutxo / background chainstate — client mechanism shipped; topology boundary
    documented.** `BlockConnected`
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

## Phase H — tests

28. **Collapse the duplicated test orchestrators.** `SyncCtamToHeaderChain`
    ([`validation_block_tests.cpp:104`](../../../../../src/test/validation_block_tests.cpp)) and
    `SyncCtamToActiveChain` ([`setup_common.cpp:455`](../../../../../src/test/util/setup_common.cpp))
    onto the production orchestrator; delete `replay_dumped_headers_to_ctam`'s obsolete
    commit-every-10-blocks model.

29. **Fix the regtest bech32 hrp mismatch** — [`fixes/functional.md`](fixes/functional.md), still
    open: `address.py:50` hardcodes `bcrt1` while regtest's hrp is `bngr`, which breaks
    `_initialize_chain()` for every test with `setup_clean_chain = False`. Blocks the generic
    functional suite regardless of CTAM.

30. **Per-node CTAM port allocation** in the functional harness — blocks reorg test 5 (two real
    nodes, two real daemons). One daemon per node is the supported model; `ctam_mining_flows.py` is
    the deliberate shared-daemon exception.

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
    retarget model that [`plan.md`](plan.md) implements.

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
