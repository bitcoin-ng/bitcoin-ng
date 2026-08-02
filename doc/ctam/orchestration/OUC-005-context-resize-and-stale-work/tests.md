# OUC-005 — tests

The CTAM 0.5.0 server has state-machine coverage for deterministic resize, branch preservation,
mixed-size rewind, persistence, and the mining interlock. The BNG integration scenarios here are
not covered. Existing GIP-0003 retarget tests
([`tests/02-retarget-memory-adjustment-test.md`](../../../bng/gip/accepted/GIP-0003-dual-mining-difficulty/tests/02-retarget-memory-adjustment-test.md)
and siblings) cover *choosing* the new `nMajorWorkCtxSize`; none covers what the resize does to
work already in flight.

## Determinism and replay order

- [ ] Two independently-built machines, resized from the same starting state by the same
      shrink, produce identical trunks. CTAM specifies this; pin it at the BNG boundary too.
- [ ] Grow then shrink back does **not** round-trip — assert explicitly whatever the true
      behaviour is, since `minrndseed.blob` fill makes it very unlikely to be the identity, and a
      test that pins the real answer is worth more than an assumption.
- [ ] Shrink then regrow during catch-up produces the same trunk when replayed epoch-by-epoch;
      jumping directly to the final size must not be substituted for that ordered history.

## Branch preservation

- [ ] A branch that survives shrink or grow keeps its own `context_size`, overlay, seed, and
      effective digest. CTAM may rebase the overlay against retained backing, but the branch view
      must remain bit-for-bit equivalent.
- [ ] A caller mid-sequence continues only under the branch's own difficulty. A request using the
      new live trunk size against that older branch must fail with `422 context-size-mismatch`.

## Ownership of the resize

- [ ] A replay path calling `EnsureContextSize` while a mining job is live receives
      `409 mining-job-running`, stops or waits for the worker to reach a terminal state, then
      retries under an explicit BNG policy.
- [ ] Mining resumes only after CTAM reports the required size, per § Step 6.

## Interactions

- [ ] Rewind across a resize boundary, with correct `tip_context_size` and
      `back_to_context_size`; wrong assertions fail atomically — shared with
      [OUC-003](../OUC-003-restart-reconciliation/tests.md), which is where the failure would
      actually be felt.
- [ ] A fast-forward run crossing an epoch boundary — shared with
      [OUC-002](../OUC-002-branch-fast-forward/tests.md) § ii. The question of *whether* a run
      must segment at the boundary is settled: it must, and `ReplayAndCommitRun` does. What is
      untested is the live-daemon behaviour — that the resize lands between segments and is
      consumed by the segment's own checkpoint commit.
- [ ] An epoch boundary arriving during a long mining job: assert the chosen client behavior
      (wait or stop), the daemon's `409` interlock, and absence of deadlock.
