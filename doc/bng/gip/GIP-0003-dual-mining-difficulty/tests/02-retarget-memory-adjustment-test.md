# Retarget scenario 2 — memory week: `nMajorWorkCtxSize` obeys `{-1, 0, +1}` exponent steps

## Purpose

`nMajorWorkCtxSize` is a base-2 exponent. Bitcoin Core's 4× jump-limit clamp still bounds the
*input* timespan, but the step it produces is capped to the KISS range **`{-1, 0, +1}`** —
at most 2× per-attempt memory cost per period ([`plan.md` §2](../rationale/decisions.md)). `GetNextCtamMajor`
([`src/pow.cpp:107-137`](../../../../../src/pow.cpp#L107-L137)) **still implements the older
±2 rule** and must be narrowed before this scenario can assert the specified bound; see
[`reorg-todo.md`](../archive/reorg-todo.md) item 36. Before GIP-0003 the field was
hardcoded to `27` in the template and only floor-checked in validation — this case is genuinely
new coverage, not a guard on inherited behaviour.

Uses the shared harness in [`00-shared-test-harness.md`](00-shared-test-harness.md).

## Test

```python
def test_memory_adjustment(self):
    node = self.nodes[0]
    self.advance_to_week(node, "memory")

    # on-target period -> unchanged
    c0 = self.ctx_size(node)
    self.mine_period(node, INTERVAL, SPACING)
    assert_equal(self.ctx_size(node), c0)

    # 8x too fast -> +2 steps exactly (4x difficulty == +2 in the exponent)
    before = self.ctx_size(node)
    self.advance_to_week(node, "memory")
    self.mine_period(node, INTERVAL, SPACING // 8)
    assert_equal(self.ctx_size(node), before + 2)

    # 8x too slow -> -2 steps, never below the floor 27
    before = self.ctx_size(node)
    self.advance_to_week(node, "memory")
    self.mine_period(node, INTERVAL, SPACING * 8)
    assert_equal(self.ctx_size(node), max(before - 2, 27))

    # minor rounds never move
    assert_equal(self.minor_rounds(node), 16)
```

Floor-boundary sub-case: drive the value to `28`, run one 8×-slow period → `27` (a `-1` step
because `-2` would underflow), another slow period → still `27`. The floor composes with the step
clamp (`std::clamp<int>(..., BNG_MAJOR_WORK_CTX_SIZE_DEFAULT, ...)`,
[`src/pow.cpp:134-135`](../../../../../src/pow.cpp#L134-L135)).

## Implementation status

**Partially implemented**, up-direction only. `Gip0003DualPowTest.phase_c_memory_week_raises_ctx_size`
in
[`test/functional/feature_dual_pow.py`](../../../../../test/functional/feature_dual_pow.py#L130-L163)
mines two fast intervals in a memory week and asserts `major_work_ctx_size` is monotonically
non-decreasing and reaches `>= 29`, plus asserts the CTAM daemon's live `context_size` tracks the
tip (`status["context_size"] == final_ctx`) — but only checks `assert_greater_than_or_equal`, not
the exact `+2`-step clamp value, and does not cover on-target (unchanged), too-slow (down-clamp),
the floor-boundary sub-case, or an explicit `minor_rounds` assertion. Given `-test=powretargeting`
only ever moves the dial upward in the current harness (per the "drive down only after up" caveat
in [`00-shared-test-harness.md`](00-shared-test-harness.md#regtest-prerequisites)), the down-clamp
and floor sub-cases are the parts most likely to need harness work, not just new assertions.

## Success criteria

- Memory-week adjustments move `nMajorWorkCtxSize` by at most one step in either direction per
  period, hit the clamp exactly, respect the `27` floor, and keep `nMinorWorkRounds == 16`.
- A timespan extreme enough to have produced `±2` under the old rule produces `±1`.
