#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""A node and the store of its CTAM server, across restarts of either.

The CTAM server keeps every block it connected and writes each one to its
store. The node keeps no server state in step with its chain: it connects the
blocks the server lacks, at startup and when a connect or a search finds a
parent missing. A running node connects at most two epochs of them and refuses
past that; a node start has no limit. Each case here takes blocks away from the server, or takes the
server or the node away, and checks that the server ends up holding the node's
active chain, and how many blocks the node had to connect to get there.

The epoch is 12 blocks, so the chain crosses several epoch boundaries and a
restarted server loads base-state dumps as well as the blocks' own deltas.

Whether a loaded store is the one the chain derives is not checked here: that
is `-ctamverifychain`, in ctam_verifychain.py.
"""

import shutil
from pathlib import Path

from test_framework.address import ADDRESS_BCRT1_UNSPENDABLE
from test_framework.authproxy import JSONRPCException
from test_framework.test_framework import BitcoinTestFramework
from test_framework.test_node import ErrorMatch
from test_framework.util import assert_equal, assert_greater_than, assert_greater_than_or_equal, ctam_port

from ctam_server_bootstrap import CtamUnavailable, ctam_blocks, ctam_context, start_ctam_server  # noqa: E402 (path set by test_framework)

EPOCH_BLOCKS = 12
CHAIN_BLOCKS = 40
#: How far a restored copy of the store lags the node's chain: more than two epochs.
LAG_BLOCKS = 30
#: The most blocks a running node connects for a server that lacks them: two epochs.
REPAIR_LIMIT_BLOCKS = 2 * EPOCH_BLOCKS
REPAIR_REFUSED = f"The CTAM server lacks more than {REPAIR_LIMIT_BLOCKS} block(s) (2 epochs) of the lineage"
#: How many recent blocks every node start re-proves (-checkblocks).
RECHECK_BLOCKS = 6

RECHECK_LOG = f"Re-verified the CTAM work proof of the last {RECHECK_BLOCKS} block(s)"


def connected_log(count):
    return f"Connected {count} block(s) the CTAM server did not have"


class CtamServerStoreTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.epoch_blocks = EPOCH_BLOCKS
        self.extra_args = [[f"-checkblocks={RECHECK_BLOCKS}"]]

    @property
    def node(self):
        return self.nodes[0]

    def server_blocks(self):
        return ctam_blocks(self.ctam_url(0))["blocks"]

    def chain_ids(self):
        return [self.node.getblockhash(h) for h in range(self.node.getblockcount() + 1)]

    def start_node_expecting(self, connected):
        """Start the node; its startup connects exactly `connected` blocks and
        re-proves the most recent ones."""
        with self.node.assert_debug_log([connected_log(connected), RECHECK_LOG], timeout=60):
            self.start_node(0)

    def copy_store(self, name):
        """Stop the server, copy its store aside, and start it again."""
        state_dir = self.stop_ctam_server(0)
        copy = Path(self.options.tmpdir) / f"ctam_store_{name}"
        shutil.copytree(state_dir, copy)
        self.start_ctam_server_for(0, state_dir=state_dir)
        return copy

    def replace_store(self, copy):
        """Stop the server and start it on a copy of the store taken earlier."""
        state_dir = self.stop_ctam_server(0)
        shutil.rmtree(state_dir)
        shutil.copytree(copy, state_dir)
        self.start_ctam_server_for(0, state_dir=state_dir)

    def fall_behind(self, lag):
        """Mine `lag` blocks, then put the server back on the store it had before them."""
        copy = self.copy_store(f"lag_{lag}")
        self.generate(self.node, lag)
        self.replace_store(copy)

    def assert_repair_refused(self):
        """Mining fails on the repair limit, and connects nothing on the server."""
        height = self.node.getblockcount()
        held = self.server_blocks()
        try:
            self.generate(self.node, 1, sync_fun=self.no_op)
        except JSONRPCException as e:
            assert REPAIR_REFUSED in e.error["message"], e.error["message"]
        else:
            raise AssertionError("the node mined on a server past the repair limit")
        assert_equal(self.node.getblockcount(), height)
        assert_equal(self.server_blocks(), held)

    def server_restarts_on_its_store(self):
        self.log.info("The server restarts on its store under a running node: it holds every block it held")
        before = ctam_blocks(self.ctam_url(0))
        self.restart_ctam_server(0)
        assert_equal(ctam_blocks(self.ctam_url(0)), before)
        self.assert_ctam_holds_chain(0)

        self.generate(self.node, 1)
        self.assert_ctam_holds_chain(0)
        assert_equal(self.server_blocks(), before["blocks"] + 1)

    def server_is_killed(self):
        self.log.info("The server is killed under a running node: the node connects what the store had not written")
        held = self.server_blocks()
        self.restart_ctam_server(0, kill=True)
        assert_greater_than_or_equal(held, self.server_blocks())

        self.generate(self.node, 1)
        self.assert_ctam_holds_chain(0)
        assert_equal(self.server_blocks(), held + 1)

    def server_falls_behind_by_the_repair_limit(self):
        self.log.info("The server falls two epochs behind a running node: the node connects them and mines")
        self.fall_behind(REPAIR_LIMIT_BLOCKS)
        held = self.server_blocks()

        self.generate(self.node, 1)
        self.assert_ctam_holds_chain(0)
        assert_equal(self.server_blocks(), held + REPAIR_LIMIT_BLOCKS + 1)

    def server_falls_behind_past_the_repair_limit(self):
        self.log.info("The server falls one block more than two epochs behind a running node: mining is refused until the node restarts")
        self.fall_behind(REPAIR_LIMIT_BLOCKS + 1)
        self.assert_repair_refused()

        self.stop_node(0)
        self.start_node_expecting(connected=REPAIR_LIMIT_BLOCKS + 1)
        self.generate(self.node, 1)
        self.assert_ctam_holds_chain(0)

    def server_loses_its_store(self):
        self.log.info("The server comes back on an empty store under a running node: mining is refused, and a node start connects the whole chain")
        height = self.node.getblockcount()
        assert_greater_than(height, REPAIR_LIMIT_BLOCKS)
        self.restart_ctam_server(0, wipe_state=True)
        assert_equal(self.server_blocks(), 1)
        self.assert_repair_refused()

        self.stop_node(0)
        self.start_node_expecting(connected=height)
        self.generate(self.node, 1)
        self.assert_ctam_holds_chain(0)
        assert_equal(self.server_blocks(), height + 2)

    def node_restarts_on_a_server_that_holds_its_chain(self):
        self.log.info("The node restarts on a server that holds its chain: it connects nothing")
        ids = self.chain_ids()
        held = self.server_blocks()
        self.stop_node(0)
        self.start_node_expecting(connected=0)
        assert_equal(self.chain_ids(), ids)
        assert_equal(self.server_blocks(), held)

    def node_restarts_on_a_server_behind_its_chain(self):
        self.log.info("The node restarts on an older copy of the store: it connects the blocks mined since")
        copy = self.copy_store("behind")
        old_tip = {"hash": self.node.getbestblockhash(), "nHeight": self.node.getblockcount()}
        self.generate(self.node, LAG_BLOCKS)
        ids = self.chain_ids()

        self.stop_node(0)
        self.replace_store(copy)
        assert_equal(ctam_blocks(self.ctam_url(0))["tips"], [old_tip])

        self.start_node_expecting(connected=LAG_BLOCKS)
        assert_equal(self.chain_ids(), ids)
        self.assert_ctam_holds_chain(0)

    def node_leaves_blocks_the_server_holds(self):
        self.log.info("The node leaves three blocks for a fork: the server keeps both branches, and going back costs it nothing")
        url = self.ctam_url(0)
        height = self.node.getblockcount()
        left_tip = {"hash": self.node.getbestblockhash(), "nHeight": height}
        left = [self.node.getblockhash(h) for h in range(height - 2, height + 1)]
        held = self.server_blocks()

        self.node.invalidateblock(left[0])
        assert_equal(self.node.getblockcount(), height - 3)
        assert_equal(self.server_blocks(), held)

        # To another address than the chain's, or the block mined here is the
        # one just invalidated.
        self.generatetoaddress(self.node, 1, ADDRESS_BCRT1_UNSPENDABLE)
        fork_tip = {"hash": self.node.getbestblockhash(), "nHeight": height - 2}
        blocks = ctam_blocks(url)
        assert_equal((blocks["blocks"], blocks["branches"]), (held + 1, 2))
        assert left_tip in blocks["tips"] and fork_tip in blocks["tips"], blocks["tips"]

        self.log.info("  the node restarts on the fork: the server still holds the blocks it left")
        self.restart_node(0)
        assert_equal(self.node.getbestblockhash(), fork_tip["hash"])
        self.assert_ctam_holds_chain(0)
        for block_hash in left:
            assert ctam_context(url, block_hash) is not None
        assert_equal(self.server_blocks(), held + 1)

        self.log.info("  the node goes back to the longer branch: the server connects no block")
        self.node.reconsiderblock(left[0])
        assert_equal(self.node.getbestblockhash(), left_tip["hash"])
        self.assert_ctam_holds_chain(0)
        assert_equal(self.server_blocks(), held + 1)

        self.generate(self.node, 1)
        self.assert_ctam_holds_chain(0)

    def node_refuses_to_start_without_a_server(self):
        self.log.info("The node refuses to start with no server reachable, and starts once one is")
        ids = self.chain_ids()
        self.stop_node(0)
        state_dir = self.stop_ctam_server(0)
        self.node.assert_start_raises_init_error(expected_msg="No CTAM server at", match=ErrorMatch.PARTIAL_REGEX)

        self.start_ctam_server_for(0, state_dir=state_dir)
        self.start_node_expecting(connected=0)
        assert_equal(self.chain_ids(), ids)

    def node_cannot_mine_while_the_server_is_down(self):
        self.log.info("The node cannot mine while the server is down, and mines once it is back")
        height = self.node.getblockcount()
        state_dir = self.stop_ctam_server(0)
        try:
            self.generate(self.node, 1, sync_fun=self.no_op)
        except JSONRPCException as e:
            self.log.info(f"  mining refused: {e.error['message']}")
        else:
            raise AssertionError("the node mined a block with no CTAM server")
        assert_equal(self.node.getblockcount(), height)

        self.start_ctam_server_for(0, state_dir=state_dir)
        self.generate(self.node, 1)
        self.assert_ctam_holds_chain(0)

    def node_is_killed(self):
        self.log.info("The node is killed: it comes back at or below its height, on a server that holds its chain")
        height = self.node.getblockcount()
        self.node.kill_process()
        with self.node.assert_debug_log([RECHECK_LOG], timeout=60):
            self.start_node(0)
        recovered = self.node.getblockcount()
        assert_greater_than_or_equal(recovered, 1)
        assert_greater_than_or_equal(height, recovered)
        self.log.info(f"  killed at height {height}, back at {recovered}")
        # The server holds the blocks the node lost, so the node's tip need
        # not be one of the server's.
        self.assert_ctam_holds_chain(0, tip_is_a_server_tip=False)

        self.generate(self.node, 1)
        self.assert_ctam_holds_chain(0)

    def both_restart_again_and_again(self):
        self.log.info("Both processes restart in turn, the server killed every other time")
        for cycle in range(3):
            self.generate(self.node, 2)
            self.restart_ctam_server(0, kill=bool(cycle % 2))
            self.generate(self.node, 1)
            ids = self.chain_ids()

            self.stop_node(0)
            self.restart_ctam_server(0)
            self.start_node_expecting(connected=0)
            assert_equal(self.chain_ids(), ids)
            self.assert_ctam_holds_chain(0)

    def server_refuses_a_store_with_a_gap(self):
        self.log.info("A store missing a block in the middle: the server refuses it, and an empty store gets the chain back")
        ids = self.chain_ids()
        height = len(ids) - 1
        self.stop_node(0)
        state_dir = Path(self.stop_ctam_server(0))

        # The block deltas of one branch, in the order they were connected;
        # removing one that is not the last leaves a gap.
        deltas = sorted(p.parent for p in state_dir.glob("e0/b0/k*/l*/meta.json"))
        assert_greater_than_or_equal(len(deltas), 3)
        shutil.rmtree(deltas[1])

        try:
            start_ctam_server(port=ctam_port(0), state_dir=state_dir, chain=self.chain, epoch_blocks=EPOCH_BLOCKS)
        except CtamUnavailable as e:
            assert f"{deltas[1]}: small delta missing" in str(e), str(e)
        else:
            raise AssertionError("the CTAM server started on a store with a gap")

        shutil.rmtree(state_dir)
        self.start_ctam_server_for(0, state_dir=str(state_dir))
        self.start_node_expecting(connected=height)
        assert_equal(self.chain_ids(), ids)
        self.assert_ctam_holds_chain(0)

        self.generate(self.node, 1)
        self.assert_ctam_holds_chain(0)

    def run_test(self):
        self.assert_ctam_at_genesis(0)
        self.log.info("Mine %d blocks; the server connects each one", CHAIN_BLOCKS)
        self.generate(self.node, CHAIN_BLOCKS)
        self.assert_ctam_holds_chain(0)
        assert_equal(self.server_blocks(), CHAIN_BLOCKS + 1)

        self.server_restarts_on_its_store()
        self.server_is_killed()
        self.server_falls_behind_by_the_repair_limit()
        self.server_falls_behind_past_the_repair_limit()
        self.server_loses_its_store()
        self.node_restarts_on_a_server_that_holds_its_chain()
        self.node_restarts_on_a_server_behind_its_chain()
        self.node_leaves_blocks_the_server_holds()
        self.node_refuses_to_start_without_a_server()
        self.node_cannot_mine_while_the_server_is_down()
        self.node_is_killed()
        self.both_restart_again_and_again()
        self.server_refuses_a_store_with_a_gap()


if __name__ == '__main__':
    CtamServerStoreTest(__file__).main()
