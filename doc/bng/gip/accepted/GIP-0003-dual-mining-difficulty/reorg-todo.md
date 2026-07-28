# TODO — BNG as controller: reorg, tip movement, and CTAM alignment

Planning doc, 2026-07-27. A numbered work list for finishing the orchestration layer: BNG decides
the chain, and the CTAM trunk follows it exactly, across connect, disconnect, reorg, epoch
boundaries and restart.

Sources this consolidates: [`reorg-n-ctam-orchestration.md`](reorg-n-ctam-orchestration.md) (the
design record, still `Status: not implemented` in its header though parts have since landed),
[`plan.md`](plan.md) §5, [`tests/README.md`](tests/README.md), the five use cases in
[`doc/ctam/orchestration/`](../../../../ctam/orchestration/README.md), and the gap table in
[`doc/ctam/integration.md`](../../../../ctam/integration.md).

Reviewed against the CTAM `0.4.0..0.5.0` code, API reference, changelog, and implemented
CTAM-0004/0005/0006 proposals on 2026-07-27.

Ordering rule: **items 1–6 gate almost everything else.** The C++ client still calls a route CTAM
0.4.0 deleted and does not implement the additional 0.5.0 request/response fields, so every
rewind-shaped path is dead code against a current daemon.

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
  `ConnectTip`/`DisconnectTip` as the design record proposed. Items 12–15 decide whether that
  stays.
- `GetCtamTrunkMutex()` serializes trunk mutation across mine / connect / disconnect / reconcile.

## Decisions needed before the code they gate

| # | Decision | Gates |
|---|---|---|
| D1 | Protocol policy for decreasing `nMajorWorkCtxSize` (CTAM mechanics are defined; GIP scheduling is not) | 22, reorg test 3 & 4 |
| D2 | Epoch transition policy after CTAM's enforced mining interlock: wait for the job, or stop it and retry resize | 21, 24 |
| D3 | Hook point: keep the async validation-interface path, or move to inline `ConnectTip`/`DisconnectTip` | 12–16 |
| D4 | Use CTAM 0.5 tip preconditions/codes for request staleness; decide how BNG surfaces a mining job made stale after creation | 8, 17 |

### Resolved 2026-07-28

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
  priced per epoch instead, in aggregate: +1/+2 exponent steps make every attempt 2×/4× more
  expensive, network throughput falls by that factor, blocks slow, and the next energy retarget
  reads that from the timing. Unblocks item 26 (assert chain selection never consults CTAM) and
  reorg test 6.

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

5. **Add `POST /admin/state/save` (and decide on `/load`).** Needed for item 27 and for explicit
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
   nesting or make the retry/rebuild path explicit and tested. Ties to D4.

9. **Give `CheckCtamProofOfWork` a failure taxonomy.** It collapses every exception into
   `LogWarning` + `return false`, so a daemon timeout, a `422` size mismatch and a genuinely bad
   digest are indistinguishable — and all three reject the block. Parse the RFC 7807 `code`
   field and separate "this header is invalid", "our selected branch/size is wrong", "the trunk
   moved", and "we could not evaluate it".

## Phase C — the stateful verifier (OUC-001), the missing half of validation

10. **Implement verify-off-the-tip.** Fork with tip preconditions, rewind to the header's parent
    with both checkpoint-size assertions, hash with `clone_from` at the returned historical
    branch size, release the branch, and never commit. This is the first time "verify against
    `[p-k]`" is implementable —
    before 0.4.0 the only way to reach an earlier state was to move the trunk, which validation is
    not entitled to do.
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

12. **Resolve D3, then make the hook match it.** Today's `BlockConnected` / `BlockDisconnected`
    callbacks run on the validation-interface background thread, *after* the tip has already moved
    under `cs_main`. That is what makes a blocking REST call legal there — but it means the trunk
    **lags the tip by an unbounded interval**, and nothing waits for it.

13. **Close the lag window before anything that requires trunk == tip.** `SolveHeader` asserts
    `RequireCtamTrunkState(tip)` and throws when the trunk has not caught up
    ([`ctam_miner.cpp:170-172`](../../../../../src/node/ctam_miner.cpp)), so a template built after
    a reorg but before the VI queue drains fails that precondition. Add an explicit barrier — drain
    the queue, or reconcile on demand — at template build and at `getblocktemplate` / `generate*`.

14. **Choose and verify the reorg transition shape.** `ActivateBestChainStep` disconnects to the fork
    point and then connects forward, but it can return early and be re-entered
    ([`:3321`–`:3397`](../../../../../src/validation.cpp)), so CTAM sees the sequence in slices.
    The staged shape pure-pops to the common ancestor and then commits forward one block at a
    time. CTAM 0.5.0 also permits a mutated rewind branch to atomically replace the suffix. Decide
    whether to use that capability; if so, never collapse multiple adopted blocks into one
    operand where later one-block disconnect is required. In either shape, confirm a
    partially-applied reorg leaves the trunk on a real block of some chain and the next slice
    repairs rather than compounds.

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
    collapse into the same repair reason. Ties to D4.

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

21. **Resolve D2 (resize authority and job policy).** `EnsureContextSize` resizes whenever the
    live size differs; `impl-branch-managed-mining.md` § Step 6 forbids mining from silently
    resizing. CTAM 0.5.0 now makes the overlap fail closed with `409 mining-job-running`, so a
    replay path cannot resize the machine out from under a worker. BNG still must choose one
    owner and whether an epoch transition waits for the job or stops it, waits for terminal
    status, and retries.

22. **Resolve D1 (protocol shrink policy) and implement the retarget→resize→checkpoint
    sequence.** CTAM 0.5.0 defines the daemon mechanics: shrink changes the logical limit,
    preserves reachable backing, records a pending transition, and requires the next ordinary
    commit to carry checkpoint metadata. What remains undecided is whether/how GIP-0003 permits
    `nMajorWorkCtxSize` to decrease and which block owns the transition. Blocks reorg test 3.

23. **Use mixed-size rewind across epoch boundaries.** Supply the tip and target context-size
    assertions derived from BNG ancestry, parse the returned historical branch size, and test
    grow, shrink, alternating transitions, and a restart with pending resize data. A resize no
    longer truncates the runway. Fall back only when `/status.rewind_usable_depth` or a typed
    history error says retained history is unavailable.

## Phase F — fast-forward (OUC-002)

24. **Segmented fast-forward instead of branch/commit per block.** One branch, many replays, one
    commit — but segment at (a) every epoch boundary, because CTAM 0.5.0 branches preserve their
    own logical size and do not change size when the live trunk resizes, and (b) every N blocks,
    since one commit is one rewind operand and an unsegmented run leaves you able to rewind to
    *before* it and nowhere inside. Apply all epoch transitions in order. Cold-start catch-up is
    the clear win; mid-chain is a judgement call.

## Phase G — reconciliation and persistence (OUC-003)

25. **Promote `EnsureCtamAlignedTo` from a startup-only call to the general repair entry point** —
    used by items 16, 17 and 18, and callable while the node runs. It is already `!cs_main` and
    branch-aware (it walks to genesis via `pprev`, not via the active chain), so this is wiring plus
    a re-entrancy review, not a rewrite.

26. **Confirm chain selection never consults CTAM.** `FindMostWorkChain` stays `nBits`-only —
    decided, D6 above. Assert it in a test rather than leaving it as an absence.

27. **assumeutxo / background chainstate.** `BlockConnected` skips `ChainstateRole::BACKGROUND`
    ([`ctam_sync.cpp:221`](../../../../../src/node/ctam_sync.cpp)); a snapshot jump still has no
    cheap path to a matching trunk. Item 5's `state/save` + `load` is the plausible answer — ship a
    warmed state dir alongside the snapshot. Future work; record the gap now.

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

31. **Write the seven reorg scenarios**, all currently *Not implemented*
    ([`tests/README.md`](tests/README.md)): 1 parity divergence, 2 deep rewind (needs 16), 3 CTAM
    resize resync (needs D1), 4 tip flapping (needs 3's helpers), 5 multinode (needs 30), 6
    cross-branch header rejection with chainwork staying `nBits`-only (needs 26), 7 partial-period
    fork. If item 14 adopts replacement commits, add a positive matrix for untouched pure pop vs.
    dirty replacement commit, including a later rewind of the replacement operand.

32. **Add the negative tests the invariants imply:** a commit without checkpoint fields clears the
    journal; a rewound branch reused across a commit; an ambiguous `POST` must reconcile rather than
    retry; `state_in_sync: false` after a commit; wrong rewind context-size assertions fail
    atomically; dirty rewind without replacement metadata returns `reorg-metadata-required`;
    pending resize plus metadata-free commit is rejected; stale `expect_*` returns
    `tip-mismatch`; explicit branch release changes neither trunk nor journal.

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

---

## Critical path, in one line

**1 → 2 → 4 → (10, 15) → 16 → 12/13 → 31.** Everything else parallelises, but no reorg scenario can
pass until the client stops calling a route that no longer exists.
