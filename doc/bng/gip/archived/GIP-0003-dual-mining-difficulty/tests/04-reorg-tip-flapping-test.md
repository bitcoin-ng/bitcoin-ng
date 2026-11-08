# Reorg scenario 4 — repeated tip flapping across a retarget boundary

## Purpose

Scenario 1 tests a single, clean switch from one branch to another. Real network partitions and
race conditions produce repeated flapping — the tip flips back and forth several times as each
side finds one more block before the other — and that is a materially harder case: it exercises
`DisconnectTip`/`ConnectTip` back-to-back under time pressure. Scenario 3 tests one grow and one
shrink; this scenario tests several of each in quick succession.

**Retargeted 2026-07-28.** This scenario used to be framed around §7 Q4, "consecutive
verifications may demand alternating ctx values — resize thrash". That premise is gone:
verification never resizes the live trunk ([`plan.md` §5.6](../rationale/decisions.md)). What repeats here is one
resize per *tip change*, each preceded by a job cancel (§5.5) — so the thing under stress is the
cancel → resize → restart cycle and the per-reorg bookkeeping around it, not a verification loop.

## Setup

```text
common prefix ── F
                 │
                 ├── branch A ── a1 ── a2 ── a3 ── ...
                 └── branch B ── b1 ── b2 ── b3 ── ...

Round 1: A gets a1        → tip = a1 (A ahead by 1)
Round 2: B gets b1, b2    → tip = b2 (B ahead by 1) -- reorg
Round 3: A gets a2, a3    → tip = a3 (A ahead by 1) -- reorg back
...continue for N rounds, straddling a memory-week boundary partway through
so ctx target diverges between A and B after that point.
```

## Pseudocode

```python
class ReorgTipFlappingTest(BiweeklyDifficultyTest):
    def run_test(self):
        node = self.nodes[0]
        fork_hash = node.getbestblockhash()
        a_tip = b_tip = fork_hash

        # Round 0: get branch A one block past the point where a memory-week
        # boundary will diverge ctx between the two branches.
        self.advance_to_week(node, "memory")
        a_tip = self.mine_period(node, INTERVAL, SPACING // 8)   # A: ctx grows
        a_ctx = self.ctx_size(node)

        node.invalidateblock(node.getblockhash(
            node.getblockheader(fork_hash)["height"] + 1))
        self.advance_to_week(node, "memory")
        b_tip = self.mine_period(node, INTERVAL, SPACING)         # B: ctx on-target, ~unchanged
        b_ctx = self.ctx_size(node)
        assert_not_equal(a_ctx, b_ctx)

        # Flap several times, alternating which branch is one block ahead.
        for round_n in range(N_FLAPS):
            node.reconsiderblock(a_tip)
            a_tip = self.mine_n_blocks(node, on_top_of=a_tip, n=1)
            assert_equal(node.getbestblockhash(), a_tip)
            assert_equal(self.ctx_size(node), a_ctx)
            assert_equal(self.ctam_daemon_context_size(), a_ctx)

            node.reconsiderblock(b_tip)
            b_tip = self.mine_n_blocks(node, on_top_of=b_tip, n=1)
            assert_equal(node.getbestblockhash(), b_tip)
            assert_equal(self.ctx_size(node), b_ctx)
            assert_equal(self.ctam_daemon_context_size(), b_ctx)

        # No crash, no deadlock, no stuck CTAM job across N_FLAPS*2 reorgs.
        assert node.getblockcount() > 0   # liveness sanity after the storm
```

## What this catches

- A cancel → resize → restart cycle that is safe once (scenario 3) but degrades, leaks, or races
  under rapid repetition: a cancel that is skipped or lost surfaces here as
  `409 mining-job-running` on the next resize, which §5.5 makes a bug rather than a retry.
- Any per-reorg bookkeeping (mempool resync, CTAM branch/trunk state,
  `pindexBestHeader` vs. active tip) that assumes reorgs are rare/one-shot and accumulates drift
  over repeated flips.

## Caveats

- `N_FLAPS` should be small enough to keep the test fast (3–5 round trips is likely enough to
  surface thrash bugs) but large enough to distinguish "works once" from "works repeatedly."
- Depends on the same `ctam_daemon_context_size()` helper as
  [scenario 3](03-reorg-ctam-resync-test.md); this scenario should land after or alongside it,
  since it is scenario 3's stress-test companion, not a replacement for it.
- Resize is synchronous-blocking and measured in seconds, against a 600s target spacing, so a
  bounded flap rate should not be needed. If one turns out to be, that is a finding to write down
  — not an assertion to weaken.

## Success criteria

- Every flap correctly reports the now-active branch's dial values via `getblockheader`.
- The CTAM daemon's live `context_size` tracks the active branch after every single flap, not
  just after the storm settles.
- No crash, hang, or stuck mining/verification job across repeated rapid reorgs.
