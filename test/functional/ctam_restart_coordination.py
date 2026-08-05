#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Restart coordination between a BNG node and its CTAM server.

Two processes are involved throughout, and this file names them consistently:
the *node* is `bitcoind`, and the *CTAM server* is the `ctam` REST service it
mines and verifies against. Both are daemons in the Unix sense, so neither is
ever called "the daemon" here.

Between them they hold one logical state: the node's active chain, and the
CTAM trunk that is that chain's derived proof-of-work context. Either process
can go away at any moment -- cleanly or not -- and whichever comes back first
has to re-establish the invariant that CTAM's trunk is exactly the node's
active chain prefix. Nothing else in the node works until it does: mining
needs the trunk at the tip to build a template, and header validation is
fail-closed against a trunk it cannot trust.

That reconciliation lives in two places, and this test drives both:

- `CtamNodeSync::EnsureAlignedTo()` at init.cpp step 12, the one-time startup
  reconcile, which runs after chainstate load and before P2P is accepting
  blocks. Its failure is a hard init error ("Failed to align CTAM trunk state
  to the active chain"), not a degraded start.
- `CtamNodeSync::EnsureProducerReady()`, the blocking producer barrier, which
  is what repairs a trunk that moved out from under a *running* node.

Both resolve through `EnsureCtamAlignedTo()`, which has three distinct paths
-- already aligned, rewind-to-common-ancestor plus replay, and reset plus
replay from genesis -- and which path a given restart takes depends on where
CTAM's persisted checkpoint sits relative to the node's chain. The subtests
below are ordered simplest first and are each named for the shape they pin,
so a failure identifies the path rather than just the symptom.

The last-mile check on every node restart is `RecheckRecentBlockProofs()`,
which re-proves the most recent `-checkblocks` blocks read back from disk
against the just-reconciled trunk. That is only meaningful once alignment has
succeeded, so this test runs with it enabled throughout: it is the assertion
that the reconcile produced a trunk the stored chain actually verifies
against, not merely one whose height and hash metadata happen to match.
"""

import os
import shutil
import sys
from pathlib import Path

from test_framework.ctam_trunk_identity import (
    status_is_initial_state,
)
from test_framework.test_framework import BitcoinTestFramework
from test_framework.test_node import ErrorMatch
from test_framework.util import (
    assert_equal,
    assert_greater_than_or_equal,
)

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "ctam"))
from ctam_server_bootstrap import ctam_status  # noqa: E402

# Deep enough that a reconcile has to *fast-forward*, not just replay block by
# block. ReplayAndCommitRun() batches a replay run into context-homogeneous
# segments of at most MAX_REPLAY_SEGMENT_BLOCKS (16) and commits each segment
# once, but deliberately leaves the final 16 blocks one commit each so ordinary
# rewinds stay available. A run of 16 or fewer blocks is therefore *entirely*
# granular tail and never exercises the batching at all -- which is what an
# earlier 12-block version of this test was quietly doing.
#
# 40 puts every from-genesis reconcile here well past that threshold. Segments
# also break at difficulty epochs, and regtest retargets every 4 blocks
# (nPowTargetTimespan / nPowTargetSpacing in CRegTestParams), so the batched
# head is many short segments rather than a few long ones. Either way it is
# strictly fewer commits than blocks, which is what assert_fast_forwarded()
# measures.
INITIAL_BLOCKS = 40

# How far the CTAM server's restored checkpoint lags the node in the stale-snapshot
# subtest. Comfortably above MAX_REPLAY_SEGMENT_BLOCKS so the *startup*
# reconcile, not just the live-node repair, has a run long enough to batch --
# and enough above it that the batched head is many segments rather than one or
# two, so the assertion is not one epoch-boundary shift away from a spurious
# failure. At 20 this was 20 blocks into 18 commits; at 32 the margin is wide.
STALE_LAG_BLOCKS = 32

# How many recent blocks each restart re-proves from disk against the
# reconciled trunk. Passed to bitcoind, and RecheckRecentBlockProofs() reads
# the same -checkblocks value.
RECHECK_BLOCKS = 6

# Startup log lines that prove the node did the CTAM work, not just that it
# reached the RPC port. The genesis self-check runs immediately after the
# reconcile; the recheck line reports RecentProofRecheckStatus::OK.
GENESIS_SELFCHECK_LOG = "CTAM genesis self-check matched"
RECHECK_OK_LOG = f"Re-verified the CTAM work proof of the last {RECHECK_BLOCKS} block(s)"


class CtamRestartCoordinationTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        # Every restart in this file re-proves its last RECHECK_BLOCKS blocks
        # against the trunk the reconcile just produced. Set here rather than
        # per-restart so a subtest that forgets to pass extra_args still gets
        # the check.
        self.extra_args = [[f"-checkblocks={RECHECK_BLOCKS}", "-checklevel=4"]]

    # -- helpers ----------------------------------------------------------

    @property
    def url(self):
        return self.ctam_url(0)

    @property
    def node(self):
        return self.nodes[0]

    def trunk(self):
        status = ctam_status(self.url)
        return status["bng_height"], status["bng_block_hash"]

    def assert_trunk_at_tip(self):
        """CTAM's trunk is exactly the node's active chain prefix."""
        height, block_hash = self.trunk()
        assert_equal(height, self.node.getblockcount())
        assert_equal(block_hash, self.node.getbestblockhash())

    def wait_trunk_at_tip(self):
        """As assert_trunk_at_tip, but tolerant of the validation-interface
        worker not having run its commit yet. Used after mining, never after a
        restart -- a restart's reconcile is synchronous in init, so a trunk
        that is not already at the tip there is a failure, not a race."""
        self.wait_until(lambda: self.trunk() == (
            self.node.getblockcount(), self.node.getbestblockhash()))

    def assert_persisted_at_tip(self):
        """A restart of the CTAM server alone would come back where it is now.

        The commit path persists after every block, so a CTAM server that is at
        the tip in memory but behind on disk would silently turn every CTAM
        server restart into a replay -- worth failing on directly rather than
        discovering as slowness.
        """
        status = ctam_status(self.url)
        assert_equal(status["state_in_sync"], True)
        assert_equal(status["persisted_height"], self.node.getblockcount())
        assert_equal(status["persisted_block_hash"], self.node.getbestblockhash())

    def rewind_depth(self):
        return ctam_status(self.url)["rewind_depth"]

    def assert_fast_forwarded(self, blocks_replayed, depth_before=0):
        """The reconcile committed segments, not one branch per block.

        CTAM retains exactly one rewind operand per commit, so rewind_depth
        counts commits. Ordinary mining commits every block one at a time and
        leaves depth == height; a reconcile that batched its replay leaves
        strictly fewer operands than the blocks it replayed. That difference is
        the whole observable effect of the fast-forward, and it is what
        distinguishes it from a replay that merely happened to converge.

        Asserted as an inequality rather than an exact count on purpose: the
        segment length depends on MAX_REPLAY_SEGMENT_BLOCKS, on difficulty
        epoch boundaries and on context-size changes, none of which this test
        should pin.
        """
        depth = self.rewind_depth()
        added = depth - depth_before
        assert added < blocks_replayed, (
            f"reconcile replayed {blocks_replayed} block(s) but added {added} rewind "
            f"operand(s) (depth {depth_before} -> {depth}): every block was committed "
            f"separately, so no segment was fast-forwarded"
        )
        self.log.info(
            f"  fast-forwarded {blocks_replayed} block(s) into {added} commit(s)")

    def restart_node_checked(self, *, extra_args=None):
        """Restart bitcoind and assert it did the full CTAM startup sequence."""
        self.stop_node(0)
        with self.node.assert_debug_log([GENESIS_SELFCHECK_LOG, RECHECK_OK_LOG], timeout=60):
            self.start_node(0, extra_args)

    def snapshot_state_dir(self, name, state_dir):
        """Copy a stopped CTAM server's state directory aside.

        Only ever called between stop_ctam_server() and start_ctam_server_for():
        the store writes several files, and a snapshot taken mid-write would
        fail to load for reasons that have nothing to do with what these
        subtests are about.
        """
        snapshot = os.path.join(self.options.tmpdir, f"ctam_snapshot_{name}")
        shutil.rmtree(snapshot, ignore_errors=True)
        shutil.copytree(state_dir, snapshot)
        return snapshot

    def restore_state_dir(self, snapshot, state_dir):
        shutil.rmtree(state_dir, ignore_errors=True)
        shutil.copytree(snapshot, state_dir)

    # -- subtests ---------------------------------------------------------

    def subtest_baseline(self):
        self.log.info("Baseline: a mining node's CTAM server tracks the tip and persists it")
        self.generate(self.node, INITIAL_BLOCKS)
        assert_equal(self.node.getblockcount(), INITIAL_BLOCKS)
        self.wait_trunk_at_tip()
        self.assert_persisted_at_tip()

        # The control for every fast-forward assertion below: mining commits
        # one block at a time, so a chain built by mining has exactly as many
        # rewind operands as it has blocks. Anything fewer, later, is batching.
        assert_equal(self.rewind_depth(), INITIAL_BLOCKS)

    def subtest_ctam_server_restart_under_live_node(self):
        self.log.info("CTAM server restarts cleanly under a live node: it returns at the node's tip")
        tip = self.node.getbestblockhash()
        height = self.node.getblockcount()
        trunk_hash_before = self.ctam_trunk_hash(0)

        self.restart_ctam_server(0)

        # Nothing had to be replayed: the commit path already persisted this
        # tip, so the CTAM server loads straight back onto it. This is the
        # property that keeps its restarts O(1) instead of O(chain).
        assert_equal(self.trunk(), (height, tip))
        assert_equal(ctam_status(self.url)["state_in_sync"], True)

        # T5: the same *state*, not merely the same checkpoint label.
        #
        # The two assertions above compare (height, hash) -- metadata this node
        # supplied at commit time and the CTAM server echoed back, so they
        # cannot distinguish "came back to the state it was in" from "came back
        # somewhere else and relabelled it". trunk_hash is the server's own
        # record of which state it holds, and until CTAM 0.7.0 there was
        # nothing here to compare. See tests/trunk-hash-test-reaudit.md T5.
        assert_equal(self.ctam_trunk_hash(0), trunk_hash_before)

        # ...and the node, which was never told any of this happened, can
        # still build on it.
        self.generate(self.node, 1)
        assert_equal(self.node.getblockcount(), height + 1)
        self.wait_trunk_at_tip()

    def subtest_ctam_server_crash_under_live_node(self):
        self.log.info("CTAM server is SIGKILLed under a live node: the node repairs it and keeps mining")
        height = self.node.getblockcount()

        # SIGKILL, so the CTAM server never runs its shutdown flush. Whatever
        # it comes back on is what the per-commit persist left behind, which is
        # the honest crash case; a clean SIGINT would prove less.
        self.restart_ctam_server(0, kill=True)

        # It may come back at the tip or a little behind it, depending on what
        # the last persist caught -- both are legitimate. What is not
        # legitimate is coming back *ahead* of the node's chain.
        crashed_height, _ = self.trunk()
        assert crashed_height is None or crashed_height <= height, \
            f"CTAM server returned at height {crashed_height}, ahead of the node's {height}"
        self.log.info(f"  CTAM server returned at height {crashed_height}, node is at {height}")

        # The producer barrier is what repairs it: the node has no health poll,
        # so the reconcile happens when mining next needs the trunk.
        self.generate(self.node, 1)
        assert_equal(self.node.getblockcount(), height + 1)
        self.wait_trunk_at_tip()
        self.assert_persisted_at_tip()

    def subtest_ctam_server_restart_with_wiped_state(self):
        self.log.info("CTAM server returns at the genesis zero state: the node rebuilds the whole trunk")
        height = self.node.getblockcount()

        self.restart_ctam_server(0, kill=True, wipe_state=True)

        # No checkpoint, no rewind history: EnsureCtamAlignedTo has nothing to
        # rewind to and must take the reset-and-replay-from-genesis path.
        assert_equal(self.trunk(), (None, None))
        assert status_is_initial_state(ctam_status(self.url))
        assert_equal(self.rewind_depth(), 0)

        self.generate(self.node, 1)
        assert_equal(self.node.getblockcount(), height + 1)
        self.wait_trunk_at_tip()
        self.assert_persisted_at_tip()

        # The deepest reconcile there is -- the entire chain, from nothing --
        # and the one where fast-forwarding actually pays. Everything up to the
        # last 16 blocks should have arrived in batched segments.
        self.assert_fast_forwarded(height + 1)

    def subtest_node_restart_with_live_ctam_server(self):
        self.log.info("Node restarts against an already-aligned CTAM server: the chain comes back")
        height = self.node.getblockcount()
        tip = self.node.getbestblockhash()
        trunk_hash_before = self.ctam_trunk_hash(0)

        self.restart_node_checked()

        # The failure this pins is the blunt one: a restart that brings the
        # node back at height 0 instead of where it was.
        assert_equal(self.node.getblockcount(), height)
        assert_equal(self.node.getbestblockhash(), tip)
        self.assert_trunk_at_tip()

        # T5 again, and here it is the stronger claim of the two: the node
        # restarted, so alignment ran. Coming back to the same *label* only
        # says alignment agreed with itself; coming back to the same trunk_hash
        # says it put the CTAM server in the state it was actually in.
        assert_equal(self.ctam_trunk_hash(0), trunk_hash_before)

        self.generate(self.node, 1)
        self.wait_trunk_at_tip()

    def subtest_node_restart_from_stale_ctam_checkpoint(self):
        self.log.info("Node restarts against a CTAM server behind its chain: alignment replays forward")
        # Snapshot the CTAM server where it is now, mine past it, then hand the
        # node back the old checkpoint. This is a CTAM server restored from a
        # backup, or one whose persist fell behind before a crash.
        state_dir = self.stop_ctam_server(0)
        snapshot = self.snapshot_state_dir("stale", state_dir)
        self.start_ctam_server_for(0, state_dir=state_dir)
        stale_height = self.node.getblockcount()

        self.generate(self.node, STALE_LAG_BLOCKS)
        height = self.node.getblockcount()
        tip = self.node.getbestblockhash()
        self.wait_trunk_at_tip()

        self.stop_node(0)
        state_dir = self.stop_ctam_server(0)
        self.restore_state_dir(snapshot, state_dir)
        self.start_ctam_server_for(0, state_dir=state_dir)
        assert_equal(self.trunk()[0], stale_height)
        # The restored stack carries one operand per block the snapshot was
        # built by mining, so this is the floor the replay adds to.
        depth_before = self.rewind_depth()

        with self.node.assert_debug_log([GENESIS_SELFCHECK_LOG, RECHECK_OK_LOG], timeout=60):
            self.start_node(0)

        assert_equal(self.node.getblockcount(), height)
        assert_equal(self.node.getbestblockhash(), tip)
        self.assert_trunk_at_tip()

        # The restored trunk is a strict ancestor of the node's chain, so
        # alignment replays forward from the checkpoint without rewinding
        # anything -- and batches that run, since it is longer than the
        # granular tail.
        self.assert_fast_forwarded(STALE_LAG_BLOCKS, depth_before)

    def subtest_node_restart_with_ctam_server_ahead(self):
        self.log.info("Node restarts against a CTAM server ahead of its chain: alignment rewinds")
        # Take the node back down its own chain with invalidateblock, so the
        # CTAM server's persisted checkpoint sits on blocks the node no longer
        # considers active -- but which are still in its block index, so the
        # reconcile can find a common ancestor and rewind rather than reset.
        ahead_height = self.node.getblockcount()
        state_dir = self.stop_ctam_server(0)
        snapshot = self.snapshot_state_dir("ahead", state_dir)
        self.start_ctam_server_for(0, state_dir=state_dir)

        target = self.node.getblockhash(ahead_height - 3)
        # Read before invalidating: afterwards this height is off the end of
        # the active chain and getblockhash() would refuse it.
        invalidated = self.node.getblockhash(ahead_height - 2)
        self.node.invalidateblock(invalidated)
        assert_equal(self.node.getblockcount(), ahead_height - 3)
        assert_equal(self.node.getbestblockhash(), target)
        self.wait_trunk_at_tip()

        self.stop_node(0)
        state_dir = self.stop_ctam_server(0)
        self.restore_state_dir(snapshot, state_dir)
        self.start_ctam_server_for(0, state_dir=state_dir)
        assert_equal(self.trunk()[0], ahead_height)

        with self.node.assert_debug_log([GENESIS_SELFCHECK_LOG, RECHECK_OK_LOG], timeout=60):
            self.start_node(0)

        # The invalidation is persisted, so the node comes back on the shorter
        # chain and the trunk has to be walked back to it.
        assert_equal(self.node.getblockcount(), ahead_height - 3)
        assert_equal(self.node.getbestblockhash(), target)
        self.assert_trunk_at_tip()

        # Put the chain back for the subtests that follow: they assume the
        # node's tip only ever moves forward.
        self.node.reconsiderblock(invalidated)
        assert_equal(self.node.getblockcount(), ahead_height)
        self.wait_trunk_at_tip()

    def subtest_node_refuses_to_start_without_ctam_server(self):
        self.log.info("Node with no CTAM server reachable fails init instead of starting misaligned")
        height = self.node.getblockcount()
        tip = self.node.getbestblockhash()

        self.stop_node(0)
        state_dir = self.stop_ctam_server(0)

        # A reachable CTAM server is mandatory on every path: without one the
        # node cannot prove or verify anything, so starting "degraded" is not
        # an option it has.
        self.node.assert_start_raises_init_error(
            expected_msg="Failed to align CTAM trunk state to the active chain",
            match=ErrorMatch.PARTIAL_REGEX,
        )

        self.start_ctam_server_for(0, state_dir=state_dir)
        with self.node.assert_debug_log([GENESIS_SELFCHECK_LOG, RECHECK_OK_LOG], timeout=60):
            self.start_node(0)
        assert_equal(self.node.getblockcount(), height)
        assert_equal(self.node.getbestblockhash(), tip)
        self.assert_trunk_at_tip()

    def subtest_node_crash_restart(self):
        self.log.info("Node is SIGKILLed with its CTAM server live: the restart reconciles both")
        height = self.node.getblockcount()

        self.node.kill_process()
        with self.node.assert_debug_log([GENESIS_SELFCHECK_LOG, RECHECK_OK_LOG], timeout=60):
            self.start_node(0)

        # A killed node can lose an unflushed chainstate suffix and come back
        # lower, which leaves the CTAM server ahead and is exactly what the
        # startup reconcile is for. It must not come back at genesis, and
        # whatever it does come back at, the trunk must agree.
        recovered = self.node.getblockcount()
        assert_greater_than_or_equal(recovered, 1)
        assert_greater_than_or_equal(height, recovered)
        self.log.info(f"  node was at height {height} when killed, recovered at {recovered}")
        self.assert_trunk_at_tip()

        self.generate(self.node, 1)
        self.wait_trunk_at_tip()

    def subtest_both_restart_together(self):
        self.log.info("Both processes go down together: the CTAM server must lead the node back up")
        height = self.node.getblockcount()
        tip = self.node.getbestblockhash()

        self.stop_node(0)
        state_dir = self.stop_ctam_server(0)
        # CTAM server first, deliberately. The node's startup reconcile is
        # synchronous and fail-closed, so the reverse order is the init error
        # asserted in subtest_node_refuses_to_start_without_ctam_server -- a
        # supervisor restarting the pair has to order it this way.
        self.start_ctam_server_for(0, state_dir=state_dir)
        with self.node.assert_debug_log([GENESIS_SELFCHECK_LOG, RECHECK_OK_LOG], timeout=60):
            self.start_node(0)

        assert_equal(self.node.getblockcount(), height)
        assert_equal(self.node.getbestblockhash(), tip)
        self.assert_trunk_at_tip()

    def subtest_repeated_restart_cycles(self):
        self.log.info("Repeated restarts of both processes stay aligned across cycles")
        for cycle in range(3):
            self.generate(self.node, 2)
            self.wait_trunk_at_tip()
            height = self.node.getblockcount()
            tip = self.node.getbestblockhash()

            # Alternate which process dies first and how, so no single cycle
            # ordering can be the only one that works.
            self.restart_ctam_server(0, kill=bool(cycle % 2))
            self.generate(self.node, 1)
            self.wait_trunk_at_tip()

            self.stop_node(0)
            state_dir = self.stop_ctam_server(0)
            self.start_ctam_server_for(0, state_dir=state_dir)
            with self.node.assert_debug_log([GENESIS_SELFCHECK_LOG, RECHECK_OK_LOG], timeout=60):
                self.start_node(0)

            assert_equal(self.node.getblockcount(), height + 1)
            assert self.node.getbestblockhash() != tip
            self.assert_trunk_at_tip()
            self.log.info(f"  cycle {cycle}: back up at height {self.node.getblockcount()}")

    def run_test(self):
        self.subtest_baseline()
        self.subtest_ctam_server_restart_under_live_node()
        self.subtest_ctam_server_crash_under_live_node()
        self.subtest_ctam_server_restart_with_wiped_state()
        self.subtest_node_restart_with_live_ctam_server()
        self.subtest_node_restart_from_stale_ctam_checkpoint()
        self.subtest_node_restart_with_ctam_server_ahead()
        self.subtest_node_refuses_to_start_without_ctam_server()
        self.subtest_node_crash_restart()
        self.subtest_both_restart_together()
        self.subtest_repeated_restart_cycles()


if __name__ == "__main__":
    CtamRestartCoordinationTest(__file__).main()
