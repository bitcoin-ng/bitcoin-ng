#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""-ctamverifychain re-proves the chain, and the chain keeps growing after it.

A node started with -ctamverifychain resets its CTAM server and reconnects the
whole active chain. Each cycle here starts the node that way, checks that every
block keeps its id and that the server holds the chain, then mines more blocks
on top. One cycle keeps the server's state directory, one starts the server
with its state wiped.
"""

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal

from ctam_server_bootstrap import ctam_blocks, ctam_context  # noqa: E402 (path set by test_framework)

CHAIN_BLOCKS = 20
MORE_BLOCKS = 10


class CtamVerifyChainTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True

    def assert_server_holds_chain(self):
        """The server holds every block of the node's active chain, and the
        node's tip is one of its tips."""
        node = self.nodes[0]
        url = self.ctam_url(0)
        height = node.getblockcount()
        for h in range(height + 1):
            assert ctam_context(url, node.getblockhash(h)) is not None, f"server lacks the block at height {h}"
        tips = ctam_blocks(url)["tips"]
        assert {"hash": node.getbestblockhash(), "nHeight": height} in tips, tips

    def verify_and_grow(self, *, wipe_state):
        node = self.nodes[0]
        height = node.getblockcount()
        ids = [node.getblockhash(h) for h in range(height + 1)]

        self.stop_node(0)
        if wipe_state:
            self.stop_ctam_server(0, wipe_state=True)
            self.start_ctam_server_for(0)
            assert_equal(ctam_blocks(self.ctam_url(0))["blocks"], 1)

        with node.assert_debug_log([f"CTAM full-chain replay re-proved the active chain: {height} block(s) rebuilt and re-proved"]):
            self.start_node(0, ["-ctamverifychain"])

        assert_equal([node.getblockhash(h) for h in range(height + 1)], ids)
        self.assert_server_holds_chain()

        self.generate(node, MORE_BLOCKS)
        assert_equal(node.getblockcount(), height + MORE_BLOCKS)
        self.assert_server_holds_chain()

    def run_test(self):
        node = self.nodes[0]
        self.assert_ctam_at_genesis(0)

        self.log.info("Mine %d blocks", CHAIN_BLOCKS)
        self.generate(node, CHAIN_BLOCKS)
        self.assert_server_holds_chain()

        self.log.info("-ctamverifychain against the server's own state, then mine on")
        self.verify_and_grow(wipe_state=False)

        self.log.info("-ctamverifychain against a server with its state wiped, then mine on")
        self.verify_and_grow(wipe_state=True)

        self.log.info("Once more against the server's own state")
        self.verify_and_grow(wipe_state=False)
        assert_equal(node.getblockcount(), CHAIN_BLOCKS + 3 * MORE_BLOCKS)


if __name__ == '__main__':
    CtamVerifyChainTest(__file__).main()
