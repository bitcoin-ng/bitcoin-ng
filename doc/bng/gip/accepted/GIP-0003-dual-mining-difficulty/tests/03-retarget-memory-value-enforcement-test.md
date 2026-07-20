# Retarget scenario 3 — the memory value must be enforced, not just floor-checked

## Purpose

Any `nMajorWorkCtxSize >= 27` is structurally *acceptable* at the header level
([`src/validation.cpp:3956`](../../../../../../src/validation.cpp#L3956), the context-free floor
check), but `ContextualCheckBlockHeader` additionally requires the *exact* expected value:
`block.nMajorWorkCtxSize != GetNextCtamMajor(pindexPrev, consensusParams)` is rejected
`bad-ctam-major` ([`src/validation.cpp:4231`](../../../../../../src/validation.cpp#L4231)). Without
this second check a miner could ignore the retarget schedule entirely and keep mining at whatever
ctx it prefers, as long as it clears the floor. This test pins that enforcement, not just the
floor.

Uses the shared harness in [`00-shared-test-harness.md`](00-shared-test-harness.md).

## Test

```python
def test_memory_value_enforced(self):
    node = self.nodes[0]
    self.advance_to_week(node, "memory")
    expected = self.expected_next_ctx_size(node)   # what GetNextCtamMajor returns

    # >= floor but not the expected value -> rejected with the memory-specific reason
    bad_hi = self.build_block(node, ctx_size=expected + 1)
    assert_raises_rpc_error(-25, "bad-ctam-major", node.submitblock, bad_hi.serialize().hex())
    if expected - 1 >= 27:
        bad_lo = self.build_block(node, ctx_size=expected - 1)
        assert_raises_rpc_error(-25, "bad-ctam-major", node.submitblock, bad_lo.serialize().hex())

    # below the floor -> still the pre-existing floor rejection (regression guard)
    bad_floor = self.build_block(node, ctx_size=26)
    assert_raises_rpc_error(-25, "bad-major-work-ctx-size", node.submitblock, bad_floor.serialize().hex())

    # exactly expected -> accepted
    assert_equal(node.submitblock(self.build_block(node, ctx_size=expected).serialize().hex()), None)
```

A `>= 27` but wrong value moving from "accepted" (pre-GIP-0003) to `bad-ctam-major` is the
fixed→adjustable transition that is the point of GIP-0003. This is also the single-branch version
of [`06-reorg-ctx-cross-branch-rejection-test.md`](06-reorg-ctx-cross-branch-rejection-test.md)
Part A — that scenario replays a header valid *on another branch*; this one just hand-builds a
wrong value directly.

## Implementation status

**Not implemented.** No test in the tree hand-builds and submits a block with a deliberately wrong
`nMajorWorkCtxSize` — `feature_dual_pow.py` only ever mines through the normal
`generateblock`/CTAM-solve path, which by construction always produces the expected value. This
needs `build_block(ctx_size=...)`: a helper that constructs a header with the CTAM proof solved at
the *actual* consensus-expected ctx but then overwrites the serialized `nMajorWorkCtxSize` field
before `submitblock`, so the rejection is isolated to the header-field check rather than a proof
failure. Also needs `expected_next_ctx_size`, a thin RPC-or-debug wrapper around
`GetNextCtamMajor`.

## Success criteria

- A block with `nMajorWorkCtxSize >= 27` but ≠ the expected value is rejected `bad-ctam-major`;
  below-floor still rejects `bad-major-work-ctx-size`.
- Exactly the expected value is accepted.
