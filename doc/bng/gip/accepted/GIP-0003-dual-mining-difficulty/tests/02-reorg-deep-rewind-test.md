# Reorg scenario 2 — deep operational rewind (`invalidateblock`/`reconsiderblock`) across multiple periods

## Purpose

Scenario 1 covers a *competing-branch* reorg. This scenario covers the other common trigger for
rewind: an operator (or a test harness) forcing the active tip backward with `invalidateblock`,
past several retarget periods, then either re-mining forward with different timing or restoring
the original chain with `reconsiderblock`. Both dial computations
(`GetNextWorkRequired`/`GetNextCtamMajor`, [`src/pow.cpp:65-137`](../../../../../../src/pow.cpp#L65-L137))
walk `pindexPrev`'s ancestor chain fresh on every call — there is no cache to invalidate by
construction — but nothing currently exercises a multi-period `DisconnectTip` chain to confirm
that in practice, as opposed to by code inspection.

## Setup

```text
E ── M ── E  (three full adjustment periods, alternating energy/memory weeks)
│    │    │
F1   F2   F3   ← retarget boundaries, expected dial values recorded at each
                  H = F3 (current tip)

invalidateblock(block just after F1) ──► rewind past F2 and F3

remine forward from F1 with DIFFERENT per-block timing (was on-target, now 8x fast)
                  │
                  H' = new tip, expected values differ from the original run

reconsiderblock(original H) ──► restore the original chain
```

## Pseudocode

```python
class ReorgDeepRewindTest(BiweeklyDifficultyTest):
    def run_test(self):
        node = self.nodes[0]

        # Mine three periods, alternating weeks, on-target timing throughout.
        checkpoints = []
        for kind in ("energy", "memory", "energy"):
            self.advance_to_week(node, kind)
            self.mine_period(node, INTERVAL, SPACING)
            checkpoints.append((node.getbestblockhash(),
                                 self.energy_target(node), self.ctx_size(node)))

        original_tip = checkpoints[-1][0]
        rewind_target = checkpoints[0][0]   # end of period 1 (F1)

        # Deep rewind: invalidate everything after F1, past F2 and F3.
        node.invalidateblock(node.getblockhash(
            node.getblockheader(rewind_target)["height"] + 1))
        assert_equal(node.getbestblockhash(), rewind_target)
        assert_equal(self.energy_target(node), checkpoints[0][1])
        assert_equal(self.ctx_size(node), checkpoints[0][2])

        # Re-mine from F1 with DIFFERENT timing across the same two boundaries
        # (was on-target -> now 8x fast) and confirm the clamp actually fires
        # differently this time -- proof the recompute is live, not a replay
        # of whatever was cached from the invalidated chain.
        self.advance_to_week(node, "memory")
        self.mine_period(node, INTERVAL, SPACING // 8)
        fast_ctx = self.ctx_size(node)
        assert_equal(fast_ctx, checkpoints[1][2] + 2)   # +2-step clamp, not on-target's ~0

        self.advance_to_week(node, "energy")
        self.mine_period(node, INTERVAL, SPACING // 8)
        fast_bits = self.energy_target(node)
        assert_not_equal(fast_bits, checkpoints[2][1])

        # Restore the original chain and confirm its values return exactly,
        # unperturbed by the detour.
        node.reconsiderblock(original_tip)
        assert_equal(node.getbestblockhash(), original_tip)
        assert_equal(self.energy_target(node), checkpoints[2][1])
        assert_equal(self.ctx_size(node), checkpoints[2][2])
```

## What this catches

- Any dial state accidentally held outside `CBlockIndex`/ancestor-walk (a member cached on the
  chainstate, a static, a memoized `GetNextCtamMajor` result keyed only by height rather than by
  `pindexPrev`) would either fail to update on the re-mine-with-different-timing step, or fail to
  restore correctly on `reconsiderblock`.
- Confirms `DisconnectTip` leaves `CBlockIndex` entries for the invalidated blocks intact enough
  that `reconsiderblock` reproduces byte-identical dial values — a sanity check that rewind is
  non-destructive to already-computed history.

## Caveats

- `invalidateblock` on a block already several periods back requires the regtest retarget interval
  to be short enough that "several periods" is still a small number of blocks (reuse the interval
  from [`00-shared-test-harness.md`](00-shared-test-harness.md#regtest-prerequisites), e.g. 4–8 blocks/period).
- The re-mine step must cross the *same* two boundaries the original run did (one memory, one
  energy) for the "different outcome" comparison to be meaningful; if regtest timing makes that
  awkward, assert against directly-computed clamp math instead of the original run's recorded
  values.

## Success criteria

- Rewinding past three periods restores exactly the dial values recorded when that ancestor was
  first the tip.
- Re-mining forward with different timing across the same boundaries produces dial values that
  differ from the original run in exactly the way the jump-limit clamp predicts.
- `reconsiderblock` restores the original chain's dial values exactly, with no interference from
  the intervening detour.
