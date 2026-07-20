# Reorg scenario 1 — competing branches disagree on week parity at the same height

## Purpose

[`ContextualCheckBlockHeader.md`](../ContextualCheckBlockHeader.md) §"Branch and reorg behavior"
states the rule plainly: *"All expected values MUST be calculated from `pindexPrev`, not from the
active-chain tip... each header is checked against its own parent history."* Week parity
(`GetDualPowAdjustment`, [`src/pow.cpp:52-63`](../../../../../../src/pow.cpp#L52-L63)) is derived
from the **parent's median time past**, so two branches of equal height can legitimately disagree
about whether the *same nominal retarget boundary* is an energy week or a memory week, purely
because their block timestamps differ.

No existing test builds this situation. [`05-retarget-cadence-boundary-test.md`](05-retarget-cadence-boundary-test.md)
covers cadence on a single chain; the "Test requirements" list in `ContextualCheckBlockHeader.md` explicitly calls for
"side branches are evaluated from their own parents" as a required case, and README.md lists
"reorg tests where competing branches cross a week boundary differently" as target coverage that
doesn't exist yet.

## Setup

```text
                          H (retarget boundary, same height on both branches)
                          |
common prefix ── F ───────┼─── branch A: parent MTP lands in an ENERGY week
                          |     → nBits retargets at H, ctx carries forward
                          └─── branch B: parent MTP lands in a MEMORY week
                                → ctx retargets at H, nBits carries forward
```

Both branches share identical history up to fork height `F`. From `F` to `H` each branch uses a
different per-block timestamp cadence — not different content — so that `GetMedianTimePast()` at
`H`'s parent falls in different weeks per `GetDualPowAdjustment`. The difference in cadence is
otherwise unremarkable (both stay within normal jump-limit bounds); only week parity differs.

## Pseudocode

```python
class ReorgParityDivergenceTest(BiweeklyDifficultyTest):
    def run_test(self):
        node = self.nodes[0]
        fork_hash = self.mine_to_height(node, F)

        # Branch A: timestamps that put H's boundary in an energy week.
        self.advance_to_week(node, "energy")
        a_tip = self.mine_period(node, INTERVAL, SPACING)
        a_bits, a_ctx = self.energy_target(node), self.ctx_size(node)

        # Rewind to the fork point, then build branch B with a different
        # cadence that puts the SAME nominal boundary in a memory week.
        node.invalidateblock(node.getblockhash(F + 1))
        self.advance_to_week(node, "memory")
        b_tip = self.mine_period(node, INTERVAL, SPACING)
        b_bits, b_ctx = self.energy_target(node), self.ctx_size(node)

        # Branch B must have retargeted the OTHER dial than branch A did,
        # despite identical starting state and nominal boundary height.
        assert_not_equal((a_bits, a_ctx), (b_bits, b_ctx))

        # Extend A past B's height to force a reorg back onto A, then verify
        # the winning tip's dials match a fresh computation from A's own
        # ancestors -- not anything left over from B's validation.
        node.reconsiderblock(a_tip)
        self.mine_n_blocks(node, on_top_of=a_tip, n=2)
        assert_equal(node.getbestblockhash(), <extended A tip>)
        assert_equal(self.energy_target(node), a_bits)
        assert_equal(self.ctx_size(node), a_ctx)

        # And the reverse direction: reorg onto an extended B, confirm B's
        # values reassert themselves symmetrically.
        self.mine_n_blocks(node, on_top_of=b_tip, n=3)
        assert_equal(node.getbestblockhash(), <extended B tip>)
        assert_equal(self.energy_target(node), b_bits)
        assert_equal(self.ctx_size(node), b_ctx)
```

`mine_period`, `advance_to_week`, `energy_target`, `ctx_size` are the shared helpers from
[`00-shared-test-harness.md`](00-shared-test-harness.md#shared-helpers).

## What this catches

- Any implementation that memoizes week parity, or the last-computed dial values, keyed on
  something coarser than `pindexPrev` (e.g. a global "current week" instead of a per-branch
  computation) would pass a single-chain cadence test but fail here, because branch B's parity
  differs from what was last computed on branch A even though both are nominally "the same
  height."
- A template-building path (`getblocktemplate`) that doesn't recompute `GetNextCtamMajor` /
  `GetNextWorkRequired` fresh off the new tip after a reorg would hand out a stale value for the
  next block — worth asserting `getblocktemplate` in addition to `getblockheader` after each
  switch.

## Caveats

- Timestamps must be engineered so branch cadence differences stay within the jump-limit clamp
  (`[timespan/4, timespan*4]`) on *both* branches — the point is disagreement on parity, not an
  invalid transition on either side.
- `invalidateblock`/`reconsiderblock` are used here as the construction mechanism for a
  single-node test; the equivalent network-level version (two nodes actually mining competing
  branches and reorging via p2p) is [scenario 5](05-reorg-multinode-competing-miners-test.md).

## Success criteria

- Branch A and branch B, despite sharing a prefix and nominal boundary height, retarget different
  dials with different resulting values.
- Every reorg (A→B and B→A) leaves `getblockheader`/`getblocktemplate` reporting values that match
  a fresh computation from the new tip's own ancestor chain, never a value carried over from the
  branch just abandoned.
