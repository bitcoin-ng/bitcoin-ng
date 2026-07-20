# Reorg scenario 3 — CTAM daemon `context_size` resync across a reorg

## Status: partially blocked on open design questions

This scenario documents a test that GIP-0003's own planning docs flag as needed but not yet
decided. [`plan.md`](../plan.md) §5 open item 2 states resize orchestration "including reorgs
across a retarget boundary (CTAM trunk rewind interacts with context size)" is unresolved.
[`pow-retarget-diff-tests.md`](../pow-retarget-diff-tests.md) §7 sharpens this into three concrete
open questions that this scenario exercises directly:

- **Q2 (resize semantics under load):** is `/admin/context-size` safe while a mining job is
  running or branches are outstanding?
- **Q3 (shrink policy):** does shrinking the daemon on a downward retarget lose state needed to
  re-verify recent blocks at their *older, larger* ctx during a reorg?
- **Q4 (verify-time resize on reorged headers):** during a reorg, consecutive verifications may
  demand alternating ctx values — is resize-per-verify acceptable, or is a decoupled verify mode
  needed?

Write this test now as the executable spec for those questions; expect parts of it to start as
`xfail`/skip until the shrink and resize-under-load semantics are actually decided.

## Setup

```text
common prefix ── F
                 │
                 ├── branch A: one memory-week retarget, ctx 27 → 29
                 │
                 └── branch B: stays at ctx 27 (no memory-week growth before reorg point)

mine A longer → daemon resizes to 29 to keep mining/verifying A
reorg back onto an extended B → daemon must resync down to 27
```

## Pseudocode

```python
class ReorgCtamResyncTest(BiweeklyDifficultyTest):
    def run_test(self):
        node = self.nodes[0]
        fork_hash = node.getbestblockhash()

        # Branch A: grow ctx 27 -> 29 via a memory-week retarget.
        self.advance_to_week(node, "memory")
        self.mine_period(node, INTERVAL, SPACING // 8)   # fast -> +2 steps
        a_tip = node.getbestblockhash()
        assert_equal(self.ctx_size(node), 29)
        assert_equal(self.ctam_daemon_context_size(), 29)   # via CTAM /status

        # Rewind and build branch B that never enters a memory-week retarget
        # before the reorg point -- stays at the floor, 27.
        node.invalidateblock(node.getblockhash(
            node.getblockheader(fork_hash)["height"] + 1))
        self.advance_to_week(node, "energy")
        self.mine_period(node, INTERVAL, SPACING)
        b_tip = node.getbestblockhash()
        assert_equal(self.ctx_size(node), 27)
        assert_equal(self.ctam_daemon_context_size(), 27)

        # Reorg back onto extended A: daemon must grow again to mine/verify it.
        node.reconsiderblock(a_tip)
        self.mine_n_blocks(node, on_top_of=a_tip, n=1)
        assert_equal(self.ctam_daemon_context_size(), 29)

        # Reorg onto extended B: daemon must shrink back down.
        self.mine_n_blocks(node, on_top_of=b_tip, n=2)
        assert_equal(node.getbestblockhash(), <extended B tip>)
        assert_equal(self.ctam_daemon_context_size(), 27)   # Q3: shrink policy

        # Re-present the abandoned A-branch headers (as if a peer re-offered
        # them) and confirm they can still be re-verified at ctx=29 even
        # though the daemon is currently sized for B's 27.
        self.reoffer_branch_headers(node, a_tip)   # Q4: verify-time resize
```

## What this catches

- A daemon that resizes eagerly on every tip change but has no defined behavior for **shrinking**
  would either refuse the B-reorg, silently keep serving stale (too-large) context, or lose the
  ability to re-verify A's headers afterward — any of which is a real consensus-availability bug,
  not just a performance concern.
- Resize thrash: if reorgs alternate quickly between branches with different ctx (the sharper
  version of this is [scenario 4](04-reorg-tip-flapping-test.md)), a synchronous-blocking resize
  primitive on the hot path could stall mining/verification or deadlock against an in-flight job —
  Q2 asks whether the node needs to stop jobs before resizing.

## Caveats / blockers

- `ctam_daemon_context_size()` and `reoffer_branch_headers()` are not real helpers yet; they need
  the CTAM `/status` endpoint and a way to drive header-only re-validation of an abandoned branch.
- Per plan.md, **shrink semantics are explicitly "TBD"** — the shrink-assertion steps above may
  need to be written as expected-failure until a shrink policy is chosen (eager vs. lazy, per
  open question 3). Do not silently weaken the assertions to make the test pass; mark them
  `xfail` with a reference to this doc and plan.md §5 item 2 instead.
- This test should be written and land *alongside* resolving pow-retarget-diff-tests.md §7
  questions 2–4, not before — it is the acceptance test for those decisions, and its exact
  assertions depend on which way they're resolved (e.g. eager vs. lazy shrink changes what
  `ctam_daemon_context_size()` is expected to read immediately after the B-reorg vs. after the
  next mined/verified block).

## Success criteria

- Growing ctx via a reorg onto a higher-ctx branch resizes the daemon correctly, whether the
  losing branch was ahead or behind.
- Shrinking ctx via a reorg onto a lower-ctx branch does not corrupt daemon state, does not fail
  the reorg, and follows whatever shrink policy is ultimately chosen (eager or lazy) — not
  silence or an unhandled error.
- An abandoned branch's headers remain re-verifiable at their own historical ctx after the daemon
  has resized away from it, or the node explicitly and correctly reports why not.
