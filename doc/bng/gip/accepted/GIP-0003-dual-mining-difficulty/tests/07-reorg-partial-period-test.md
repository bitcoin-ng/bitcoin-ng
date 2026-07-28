# Reorg scenario 7 — reorg forks mid-window, not on a clean period boundary

## Purpose

Scenarios 1–6 all fork branches at or before a retarget boundary, so each branch's adjustment
window is either entirely shared or entirely its own. A realistic reorg can instead replace only
the last few blocks of a window — the branches share most of the interval and diverge only near
its end. Both `GetNextWorkRequired` and `GetNextCtamMajor` compute their window by walking
`DifficultyAdjustmentInterval() - 1` blocks back via `GetAncestor`
([`src/pow.cpp:101`](../../../../../../src/pow.cpp#L101) and
[`src/pow.cpp:118-120`](../../../../../../src/pow.cpp#L118-L120)) from `pindexPrev`, so this
should already be correct by construction — but nothing tests a fork landing strictly inside a
window, only forks at clean boundaries. This closes that gap.

## Setup

```text
period window:  [ w0 ── w1 ── w2 ── ... ── w(n-3) ]─ f1 ─ f2   H  (boundary)
                └───────────── shared prefix ─────┘   │    │
                                                       ├─ branch A: f1,f2 on-target timing
                                                       └─ branch B: f1',f2' 8x-fast timing

Only the LAST TWO blocks of the window differ between A and B; everything from w0 through the
fork point is byte-identical on both branches.
```

## Pseudocode

```python
class ReorgPartialPeriodTest(BiweeklyDifficultyTest):
    def run_test(self):
        node = self.nodes[0]
        self.advance_to_week(node, "memory")   # pick whichever dial is under test

        # Mine the shared prefix: window length minus the last 2 blocks.
        self.mine_period_prefix(node, INTERVAL - 2, SPACING)
        fork_hash = node.getbestblockhash()
        before = self.ctx_size(node)

        # Branch A: finish the window on-target.
        self.mine_n_blocks(node, on_top_of=fork_hash, n=2, per_block_dt=SPACING)
        a_ctx = self.ctx_size(node)   # expect ~unchanged from `before`

        # Rewind to the fork point, branch B: finish the SAME window 8x fast.
        node.invalidateblock(node.getblockhash(
            node.getblockheader(fork_hash)["height"] + 1))
        self.mine_n_blocks(node, on_top_of=fork_hash, n=2, per_block_dt=SPACING // 8)
        b_ctx = self.ctx_size(node)   # expect before + 2 (clamp) despite sharing (INTERVAL-2)/INTERVAL of the window

        # The two outcomes must differ, proving the retarget read back the
        # FULL window (shared prefix + branch-specific tail) independently
        # per branch, not a value seeded once at the fork point and reused.
        assert_not_equal(a_ctx, b_ctx)
        assert_equal(a_ctx, before)                 # on-target tail -> ~no change
        assert_equal(b_ctx, min(before + 2, MAX))    # fast tail -> full +2 clamp

        # Reorg between A and B and confirm the active tip's reported value
        # always matches a fresh full-window computation, not whatever was
        # true at the fork point before either tail was mined.
        node.reconsiderblock(<extended A tip>)
        assert_equal(self.ctx_size(node), a_ctx)
```

## What this catches

- An implementation that (incorrectly) seeds its retarget computation from some intermediate
  cached partial-window state at the fork point, rather than walking the full window fresh from
  `pindexPrev` on every call, would produce the same result on both branches here even though
  their tails differ — this is the one construction in the whole set that would expose that
  specific bug, since scenarios 1–6 never share a *partial* window across branches.
- Confirms `GetAncestor`-based window lookup works correctly when the ancestor chain forks
  partway through, not just at its endpoints.

## Caveats

- `INTERVAL` (the regtest retarget interval, e.g. 4–8 blocks per
  [`00-shared-test-harness.md`](00-shared-test-harness.md#regtest-prerequisites)) must be large
  enough that "all but the last 2 blocks" is a meaningful majority of the window — an interval of
  4 sharing 2 of 4 blocks is a weaker test than 8 sharing 6 of 8; prefer the larger end of the
  existing range here.
- `mine_period_prefix` (mine N blocks without triggering the boundary check `mine_period` performs)
  is new relative to the shared helpers in `00-shared-test-harness.md` and needs to be added
  alongside it.

## Success criteria

- Two branches sharing all but the last two blocks of a retarget window produce different,
  independently-correct retarget outcomes when their tails have different timing.
- The clamp math on the differing tail matches the same 4× energy / `{-1, 0, +1}` memory rules as
  a full-window case,
  confirming the window read is not truncated or cached at the fork point.
