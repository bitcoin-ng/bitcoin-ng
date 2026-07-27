# OUC-003 — tests

The mechanism is implemented, so unlike the other use cases these are mostly about whether the
*diagnosis* is right, not whether the operation exists.

## The three directions

- [ ] **Aligned** — clean shutdown, restart, assert `EnsureCtamAlignedTo` performs no rewind and
      no replay. The cheap case must actually be cheap; a needless full replay here would be
      invisible except as slow startup.
- [ ] **CTAM behind** — stop the daemon, advance BNG, restart, assert forward replay converges.
      Should work at any depth.
- [ ] **CTAM ahead** — the routine post-crash case, since mining commits before BNG flushes. Kill
      the node between a CTAM commit and a BNG flush, restart, assert rewind to the durable tip.
- [ ] **Divergent, not merely offset** — CTAM's checkpoint is on a chain BNG no longer considers
      active. Asserts the `LastCommonAncestor` path rather than the simple height comparison.

## Fallback boundary

- [ ] Ahead-gap of exactly `rewind_history_depth` (16) reconciles by rewind; 17 falls through to
      `AdminReset` + full replay. This boundary is a decision, not an accident, so it deserves a
      test that fails loudly if the depth changes.
- [ ] Common ancestor at genesis takes the reset path — the height-0 boundary that `Rewind`
      refuses by contract.
- [ ] Corrupt or deleted `--state-path`: assert the node starts and reconciles, and specifically
      that it does **not** fail as a consensus error. This is the load-bearing claim of the
      derived-cache contract.

## Environment coupling

- [ ] Pruned node: reconciliation must not read block bodies. Regression coverage for a hazard
      that was real in the test harness and has since been fixed.
- [ ] `-reindex` and `-reindex-chainstate`: assert CTAM state is untouched by the reindex itself
      and reconciled afterwards.
- [ ] `assumeutxo` snapshot load with existing near-*H* CTAM state — the cheap path.
- [ ] `assumeutxo` bootstrap with no prior CTAM state — the reset+replay path. Currently
      `feature_assumeutxo` fails with a trunk-height mismatch
      ([`broken_tests.md`](../../../../broken_tests.md)), so this may already be broken rather
      than merely untested.

## Mixed-size history

- [ ] Rewind spanning grow, shrink, and alternating context-size changes through the BNG client.
      CTAM 0.5.0 covers the daemon state machine; this remains integration coverage for the
      required size assertions and replay fallback when the advertised usable runway is too short.
