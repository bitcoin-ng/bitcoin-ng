#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""The CTAM server keeps the blocks it connected across a restart.

A node mines a chain; the server connects every block of it. The server is
stopped and started again on the same state directory while the node keeps
running. It comes back holding every block it held before, and the node mines
on top of them.
"""

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal

from ctam_server_bootstrap import ctam_blocks, ctam_context  # noqa: E402 (path set by test_framework)

CHAIN_BLOCKS = 20
MORE_BLOCKS = 10


class CtamServerRestartTest(BitcoinTestFramework):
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

    def run_test(self):
        node = self.nodes[0]
        self.assert_ctam_at_genesis(0)

        self.log.info("Mine %d blocks; the server connects each one", CHAIN_BLOCKS)
        self.generate(node, CHAIN_BLOCKS)
        self.assert_server_holds_chain()
        before = ctam_blocks(self.ctam_url(0))

        self.log.info("Restart the server on its state directory, the node running")
        self.restart_ctam_server(0)

        self.log.info("The server is back holding every block it held")
        assert_equal(ctam_blocks(self.ctam_url(0)), before)
        self.assert_server_holds_chain()

        self.log.info("The node mines %d more blocks on top", MORE_BLOCKS)
        self.generate(node, MORE_BLOCKS)
        assert_equal(node.getblockcount(), CHAIN_BLOCKS + MORE_BLOCKS)
        self.assert_server_holds_chain()


if __name__ == '__main__':
    CtamServerRestartTest(__file__).main()
