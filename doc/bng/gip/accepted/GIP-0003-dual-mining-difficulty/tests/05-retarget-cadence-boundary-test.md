# Retarget scenario 5 — cadence: adjustments fire only at their own week's boundaries

## Purpose

`nBits` recomputes only at period boundaries in odd (energy) weeks; `nMajorWorkCtxSize` only at
period boundaries in even (memory) weeks; parity comes from the parent's median time past, never
the candidate's own `nTime` (`GetDualPowAdjustment`,
[`src/pow.cpp:52-63`](../../../../../../src/pow.cpp#L52-L63) — deliberately not
miner-gameable, per [`ContextualCheckBlockHeader.md`](../ContextualCheckBlockHeader.md)). This
scenario walks across a boundary block-by-block rather than just comparing before/after a whole
period, to catch off-by-one and mid-period drift bugs that a coarser before/after check would miss.

Uses the shared harness in [`00-shared-test-harness.md`](00-shared-test-harness.md).

## Test

Walk block-by-block across an odd→even→odd sequence recording
`(height, parity, bits, major_work_ctx_size)`; assert:

- `bits` changes only at period boundaries whose parent MTP falls in an odd week;
- `major_work_ctx_size` changes only at period boundaries whose parent MTP falls in an even week;
- neither value ever changes outside a period boundary;
- parity is computed from the parent `mediantime` — mining a block with a far-future `nTime` in
  the last block of a week must not flip which value adjusts next.

```python
def test_cadence(self):
    node = self.nodes[0]
    trace = []
    for _ in range(3 * INTERVAL):
        header = self.mine_block(node, next_timestamp(node))
        trace.append((header["height"], self.week_of_next_block(node),
                       header["bits"], header["major_work_ctx_size"]))

    for (h0, p0, b0, c0), (h1, p1, b1, c1) in zip(trace, trace[1:]):
        at_boundary = h1 % INTERVAL == 0
        if not at_boundary:
            assert_equal((b0, c0), (b1, c1))
        elif p0 == "energy":
            assert_equal(c0, c1)          # bits may move, ctx must not
        else:
            assert_equal(b0, b1)          # ctx may move, bits must not

    # far-future nTime on the last block of a week must not flip parity
    # (parity is derived from parent MTP, not candidate time)
    self.assert_far_future_ntime_does_not_flip_parity(node)
```

## Implementation status

**Partially implemented.** `Gip0003DualPowTest.phase_b_cross_into_memory_week` in
[`test/functional/feature_dual_pow.py`](../../../../../../test/functional/feature_dual_pow.py#L113-L128)
exercises crossing an odd→even boundary via filler blocks and asserts `major_work_ctx_size` stays
frozen while doing so, which is a coarse version of the "no change outside a boundary" property —
but it does not do the full block-by-block trace-and-assert walk above, does not cover an
even→odd crossing, and does not test the far-future-`nTime`-doesn't-flip-parity edge case at all.

## Success criteria

- Adjustments fire only at period boundaries in their own week, parity derived from parent MTP.
- A candidate's own `nTime` never influences which dial adjusts next.
