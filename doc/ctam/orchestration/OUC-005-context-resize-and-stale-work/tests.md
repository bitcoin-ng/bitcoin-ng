# OUC-005 — tests

Nothing here is covered. Existing GIP-0003 retarget tests
([`tests/02-retarget-memory-adjustment-test.md`](../../../bng/gip/accepted/GIP-0003-dual-mining-difficulty/tests/02-retarget-memory-adjustment-test.md)
and siblings) cover *choosing* the new `nMajorWorkCtxSize`; none covers what the resize does to
work already in flight.

## Determinism — do first

- [ ] Two independently-built machines, resized from the same starting state by the same
      shrink, produce identical trunks. This is open question (iii), and it is the only item on
      this page that could be a consensus split rather than an inconvenience. Everything else can
      wait behind it.
- [ ] Grow then shrink back does **not** round-trip — assert explicitly whatever the true
      behaviour is, since `minrndseed.blob` fill makes it very unlikely to be the identity, and a
      test that pins the real answer is worth more than an assumption.

## Silent mutation

- [ ] A branch that survives a shrink is observably altered: build a branch, record its digest,
      shrink, assert the digest changes (or that the branch is refused). The failure mode this
      guards is a branch that keeps answering with quietly different contents.
- [ ] A caller mid-sequence on a branch when a resize lands gets an error rather than a wrong
      answer. Silent wrongness is the outcome that must not be possible.

## Ownership of the resize

- [ ] A replay path calling `EnsureContextSize` while a mining job is live: assert the
      documented mining rule (*"mining requests must not silently resize CTAM"*) is not violated
      by a resize arriving from another path — open question (i).
- [ ] Mining resumes only after CTAM reports the required size, per § Step 6.

## Interactions

- [ ] Rewind across a resize boundary (open question iv) — shared with
      [OUC-003](../OUC-003-restart-reconciliation/tests.md), which is where the failure would
      actually be felt.
- [ ] A fast-forward run crossing an epoch boundary on a single branch — shared with
      [OUC-002](../OUC-002-branch-fast-forward/tests.md) § ii. Whether the run must segment at
      the boundary is undecidable from tests until this exists.
- [ ] An epoch boundary arriving during a long mining job: assert whether the resize waits or the
      job yields (open question v), and that the outcome is not a deadlock.
