# Retarget scenario 4 — carry-forward: the non-adjusting value is byte-identical to the parent's

## Purpose

Outside its own eligible adjustment boundary, each dial must be an exact copy of the parent's
value: `GetNextCtamMajor` returns `pindexPrev->nMajorWorkCtxSize` unchanged during an energy week
([`src/pow.cpp:112-116`](../../../../../../src/pow.cpp#L112-L116)), and `GetNextWorkRequired`
returns `pindexLast->nBits` unchanged during a memory week
([`src/pow.cpp:72-74`](../../../../../../src/pow.cpp#L72-L74)). This is a small, sharp, dedicated
check because several reorg scenarios depend on it — most directly
[`06-reorg-ctx-cross-branch-rejection-test.md`](06-reorg-ctx-cross-branch-rejection-test.md) Part B,
which relies on a memory-week boundary being a *hard no-op* for `nBits` (and the symmetric fact
for ctx during energy weeks) to construct equal-work, different-ctx branches.

Uses the shared harness in [`00-shared-test-harness.md`](00-shared-test-harness.md).

## Test

```python
def assert_other_value_frozen(self, node, adjusted, parent_hash):
    prev, cur = self.header(node, parent_hash), self.header(node)
    if adjusted == "energy":
        assert_equal(cur["major_work_ctx_size"], prev["major_work_ctx_size"])
        assert_equal(cur["minor_work_rounds"],   prev["minor_work_rounds"])
    else:
        assert_equal(cur["bits"], prev["bits"])
```

Run after every adjustment in
[`01-retarget-energy-adjustment-test.md`](01-retarget-energy-adjustment-test.md) and
[`02-retarget-memory-adjustment-test.md`](02-retarget-memory-adjustment-test.md): each energy-week
retarget must leave `major_work_ctx_size`/`minor_work_rounds` untouched; each memory-week retarget
must leave `bits` untouched.

## Implementation status

**Partially implemented, inline only.** `feature_dual_pow.py` asserts the frozen side inline
within its own phases rather than as a dedicated, reusable check: Phase A asserts
`major_work_ctx_size == CTX_SIZE_DEFAULT` for every header across two energy-week boundaries
([`feature_dual_pow.py:92-93`](../../../../../../test/functional/feature_dual_pow.py#L92-L93)),
and Phase C asserts `bits == frozen_bits` for every header across two memory-week boundaries
([`feature_dual_pow.py:146`](../../../../../../test/functional/feature_dual_pow.py#L146)). What's
missing is exactly this as an isolated, general helper usable from any test (including future
down-clamp and floor sub-cases), rather than duplicated per-phase assertions.

## Success criteria

- Every adjustment leaves the other difficulty value byte-identical to the parent's, across every
  retarget in both directions (up and down), not just the up-only cases currently exercised.
