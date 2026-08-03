# Reorg scenario 3 — CTAM daemon `context_size` resync across a reorg

## Status: unblocked 2026-07-28 — write it with real assertions

The shrink policy this scenario was waiting on is decided in [`plan.md` §5.4](../rationale/decisions.md): BNG
calls resize at the memory-week boundary in either direction, CTAM owns when the memory comes
back. Write the test with real assertions — no `xfail`s. What the three questions resolve to:

- **Q2 (resize under load)** — CTAM fails closed with `409 mining-job-running`, and BNG cancels
  the job on the tip change rather than waiting ([`plan.md` §5.5](../rationale/decisions.md)). A 409 reaching a
  resize in this test is a failure, not a condition to retry around.
- **Q3 (shrink policy)** — assert the logical `/status.context_size`, which moves on the call.
  Never `backing_context_size` or resident memory: reclamation is lazy by contract.
- **Q4 (verify-time resize)** — there is none. An abandoned branch is re-verified on a CTAM
  branch at its own historical size; the live trunk size never moves for a verification, so the
  final step of this test must not observe one.

One place to stay strict: apply each epoch's size in chain order. Jumping straight to the tip's
size across a shrink diverges.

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
        # Q3: logical size only. backing_context_size may still be 29 here.
        assert_equal(self.ctam_daemon_context_size(), 27)

        # Re-present the abandoned A-branch headers (as if a peer re-offered
        # them) and confirm they can still be re-verified at ctx=29 even
        # though the daemon is currently sized for B's 27.
        # Verified on a branch at ctx=29; the live trunk stays at 27 throughout.
        self.reoffer_branch_headers(node, a_tip)
        assert_equal(self.ctam_daemon_context_size(), 27)
```

## What this catches

- A shrink on the B-reorg that is refused, silently keeps serving the too-large context, or costs
  the ability to re-verify A's headers afterward — any of which is a consensus-availability bug,
  not a performance concern.
- Verification reaching for the live trunk size. The last step re-offers A's ctx-29 headers while
  the trunk sits at 27: if `ctam_daemon_context_size()` moves, something is still resizing to
  verify, which [`plan.md` §5.6](../rationale/decisions.md) forbids.
- A cancel that never happened: a resize returning `409 mining-job-running` after a tip change
  means the job outlived the reorg. Scenario 4 is the repetition-stress version of this.

## Caveats / blockers

- `ctam_daemon_context_size()` and `reoffer_branch_headers()` are not real helpers yet; they need
  the CTAM `/status` endpoint and a way to drive header-only re-validation of an abandoned branch.
- The shrink assertions are no longer conditional (see Status above), but keep them pointed at the
  logical size. If a future helper exposes `backing_context_size`, it is diagnostic output only —
  asserting on it would encode CTAM's reclamation schedule into a BNG consensus test.
- Every reorg step in this test is a tip change, so each one cancels any running job before the
  resize (D2). Worth asserting once directly: start a job, reorg, and check the job reports
  `stopped` and the resize succeeded.

## Success criteria

- Growing ctx via a reorg onto a higher-ctx branch resizes the daemon correctly, whether the
  losing branch was ahead or behind.
- Shrinking ctx via a reorg onto a lower-ctx branch does not corrupt daemon state, does not fail
  the reorg, and moves the live `/status.context_size` on the call BNG makes at the boundary —
  not silence, not an unhandled error, and not a wait on reclamation.
- An abandoned branch's headers remain re-verifiable at their own historical ctx after the daemon
  has resized away from it, or the node explicitly and correctly reports why not.
