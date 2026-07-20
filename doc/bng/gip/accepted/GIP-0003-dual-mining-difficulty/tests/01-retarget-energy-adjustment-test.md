# Retarget scenario 1 — energy week: `nBits` obeys the 4× clamp

## Purpose

`nBits` already retargets and is enforced (`bad-diffbits`,
[`src/validation.cpp:4228`](../../../../../../src/validation.cpp#L4228)); this case mostly guards
existing Bitcoin Core behaviour plus the new week gating
(`GetDualPowAdjustment`, [`src/pow.cpp:52-63`](../../../../../../src/pow.cpp#L52-L63)) — recompute
only fires in an odd (energy) week, carrying forward otherwise
([`src/pow.cpp:72-74`](../../../../../../src/pow.cpp#L72-L74)).

Uses the shared harness in [`00-shared-test-harness.md`](00-shared-test-harness.md).

## Test

```python
def test_energy_adjustment(self):
    node = self.nodes[0]
    self.advance_to_week(node, "energy")

    # on-target period -> ~unchanged
    t0 = self.energy_target(node)
    self.mine_period(node, INTERVAL, SPACING)
    assert_approx(self.energy_target(node), t0, rel=0.05)

    # 8x too fast -> difficulty up, target clamped to exactly before//4
    before = self.energy_target(node)
    self.advance_to_week(node, "energy")
    self.mine_period(node, INTERVAL, SPACING // 8)
    assert_equal(self.energy_target(node), max(before // 4, MIN_TARGET))

    # 8x too slow -> difficulty down, target clamped to exactly before*4
    before = self.energy_target(node)
    self.advance_to_week(node, "energy")
    self.mine_period(node, INTERVAL, SPACING * 8)
    assert_equal(self.energy_target(node), min(before * 4, POW_LIMIT))
```

The exact `before // 4` / `before * 4` results are the image of `nActualTimespan` pinned to
`nPowTargetTimespan/4` / `*4` — the proof this is Bitcoin Core's rule, unmodified.

## Implementation status

**Partially implemented**, up-direction only. `Gip0003DualPowTest.phase_a_energy_week_raises_nbits`
in
[`test/functional/feature_dual_pow.py`](../../../../../../test/functional/feature_dual_pow.py#L80-L111)
mines two fast (150s) intervals and asserts `nBits` tightens monotonically at each boundary and
stays constant in between — but only checks `assert_greater_than` (direction), not the exact
`before // 4` clamp value, and does not cover the on-target (~unchanged) or too-slow (down-clamp)
sub-cases above. Closing that gap is a matter of adding the missing sub-cases to
`feature_dual_pow.py` (or a new file built on the shared harness), not new consensus code.

## Success criteria

- Energy-week adjustments move `nBits` at most 4× per period and hit the clamp exactly on 8×
  fast/slow periods.
- On-target timing leaves `nBits` ~unchanged.
