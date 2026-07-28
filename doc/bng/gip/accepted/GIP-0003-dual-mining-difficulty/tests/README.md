# GIP-0003 test scenarios — index

Two groups of scenario docs, each independently readable. Every scenario builds on the shared
harness in [`00-shared-test-harness.md`](00-shared-test-harness.md) (regtest prerequisites, the
`BiweeklyDifficultyTest` helper class, and known caveats).

- **Retarget** — single-chain behaviour of the two alternating-week difficulty dials themselves
  (`nBits` / `nMajorWorkCtxSize`): clamp math, enforcement, carry-forward, cadence.
- **Reorg** — rewind and branch-switch behaviour: what happens to those same dials, and to the CTAM
  daemon's live state, across a `DisconnectTip`/`ConnectTip` boundary.
- **P2P header relay** — the anti-DoS pre-filter a peer's incoming `headers` batch has to pass
  before any per-header work is spent, now that difficulty is two-dimensional.

"Implementation" links to the actual test file and lines where covered, or states what's missing.
Coverage is generally partial where noted — see each doc's own "Implementation status" section for
the precise gap.

## Retarget scenarios

| # | Scenario | Doc | Implementation |
|---|---|---|---|
| 1 | Energy week: `nBits` obeys the 4× clamp | [01-retarget-energy-adjustment-test.md](01-retarget-energy-adjustment-test.md) | Partial — [`feature_dual_pow.py:80-111`](../../../../../../test/functional/feature_dual_pow.py#L80-L111) (up-direction only, direction-only assertion, no on-target/down/exact-clamp cases) |
| 2 | Memory week: `nMajorWorkCtxSize` obeys `{-1, 0, +1}` exponent steps | [02-retarget-memory-adjustment-test.md](02-retarget-memory-adjustment-test.md) | Partial — [`feature_dual_pow.py:130-163`](../../../../../../test/functional/feature_dual_pow.py#L130-L163) (up-direction only, no on-target/down/floor cases) |
| 3 | Memory value enforcement (`bad-ctam-major`) | [03-retarget-memory-value-enforcement-test.md](03-retarget-memory-value-enforcement-test.md) | Not implemented — no hand-built wrong-ctx `submitblock` test exists yet |
| 4 | Carry-forward: frozen dial is byte-identical to parent's | [04-retarget-carry-forward-test.md](04-retarget-carry-forward-test.md) | Partial, inline only — [`feature_dual_pow.py:92-93`](../../../../../../test/functional/feature_dual_pow.py#L92-L93) (energy week) and [`:146`](../../../../../../test/functional/feature_dual_pow.py#L146) (memory week); no standalone reusable helper |
| 5 | Cadence: adjustments fire only at their own week's boundaries | [05-retarget-cadence-boundary-test.md](05-retarget-cadence-boundary-test.md) | Partial — [`feature_dual_pow.py:113-128`](../../../../../../test/functional/feature_dual_pow.py#L113-L128) (crosses one boundary; no full block-by-block trace, no far-future-`nTime` edge case) |
| 6 | Deterministic C++ mirror of the clamp math (optional) | [06-retarget-clamp-math-mirror-test.md](06-retarget-clamp-math-mirror-test.md) | Not implemented — no `src/test/biweekly_difficulty_tests.cpp`; only the inherited `src/test/pow_tests.cpp` exists |

## Reorg scenarios

| # | Scenario | Doc | Implementation |
|---|---|---|---|
| 1 | Competing branches disagree on week parity at the same height | [01-reorg-branch-parity-divergence-test.md](01-reorg-branch-parity-divergence-test.md) | Not implemented |
| 2 | Deep operational rewind (`invalidateblock`/`reconsiderblock`) across multiple periods | [02-reorg-deep-rewind-test.md](02-reorg-deep-rewind-test.md) | Not implemented |
| 3 | CTAM daemon `context_size` resync across a reorg | [03-reorg-ctam-resync-test.md](03-reorg-ctam-resync-test.md) | Not implemented — unblocked 2026-07-28 by the shrink decision, [plan.md](../plan.md) §5.4 |
| 4 | Repeated tip flapping across a retarget boundary | [04-reorg-tip-flapping-test.md](04-reorg-tip-flapping-test.md) | Not implemented — depends on scenario 3's helpers |
| 5 | Two real nodes, two real CTAM daemons, a real network reorg | [05-reorg-multinode-competing-miners-test.md](05-reorg-multinode-competing-miners-test.md) | Not implemented — blocked on per-node CTAM port allocation in `ctam_mining_flows.py` ([pow-retarget-diff-tests.md](../pow-retarget-diff-tests.md) §7 item 5) |
| 6 | Header valid on one branch rejected on another; chainwork stays nBits-only | [06-reorg-ctx-cross-branch-rejection-test.md](06-reorg-ctx-cross-branch-rejection-test.md) | Not implemented |
| 7 | Reorg forks mid-retarget-window, not on a clean boundary | [07-reorg-partial-period-test.md](07-reorg-partial-period-test.md) | Not implemented |

## P2P header relay scenarios

| # | Scenario | Doc | Implementation |
|---|---|---|---|
| 1 | Bad energy and/or bad memory difficulty headers from a peer must be filtered (individually and combined) | [01-p2p-mismatched-difficulty-headers-test.md](01-p2p-mismatched-difficulty-headers-test.md) | Fix implemented (`HasValidProofOfWork`, 2026-07-21), manually verified; no automated test yet |

## Other implemented CTAM/mining tests (not scenario-specific)

These exist in the tree and exercise the CTAM mining/verification path more broadly, but aren't a
1:1 match for any single scenario above:

- [`test/functional/ctam_mining_flows.py`](../../../../../../test/functional/ctam_mining_flows.py)
  — end-to-end CTAM REST mining lifecycle (job fetch, solve, submit, branch/trunk commit); the base
  class `feature_dual_pow.py` builds on.
- [`test/functional/interface_ctam_rest_mining.py`](../../../../../../test/functional/interface_ctam_rest_mining.py)
  — CTAM REST interface surface.

## Related planning docs

- [`../plan.md`](../plan.md) — implementation plan and the decision record (§5).
- [`../ContextualCheckBlockHeader.md`](../ContextualCheckBlockHeader.md) — consensus ownership and
  validation order for the two dials; source of the "each header validated against its own parent"
  rule that motivates the reorg scenarios.
- [`../pow-retarget-diff-tests.md`](../pow-retarget-diff-tests.md) — implementation history, related
  defects, and open questions (§7) that gate several reorg scenarios.
