#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""`trunk_hash` is a function of the chain, and of nothing else.

Two nodes holding the same chain report the same trunk identity, however each
of them got there -- mined it, verified it from a peer, or reorged onto it.
That is the property this file exists to keep, because it is easy to lose and
nothing else would notice: it holds only while **every** path that moves the
trunk spends exactly one commit per block.

`trunk_hash` chains one link per commit over a digest of that commit's delta
(CTAM-0008 §2). So it is deterministic across nodes exactly when the *sequence
of commits* is deterministic, and two properties give that:

1. **One hash, one commit, on every path.** Mining commits the winning overlay;
   `ConnectBlock` commits the block it connected; fast-forward, reindex and
   `-ctamverifychain` commit each replayed block on its own. A path that folded
   several blocks into one commit would fold several deltas into one link and
   land somewhere no other node can reach --
   architecture/16-trunk-hash-and-overlays.md.
2. **A rewind restores rather than chains.** Undoing a commit pops back to the
   identity the landing state recorded, so a node that reorged away from a
   branch is left where it would have been had it never seen that branch. If a
   rewind chained a *new* link instead, a reorged node could never agree with a
   node that synced the winning chain directly, and no cadence rule would fix
   it.

Case 3 is the one that tests (2), and it is the reason this file is worth more
than the single-node assertion in ctam_reindex_state_identity.py.

What this does **not** claim: that `trunk_hash` is the right way to ask whether
two nodes agree. `(height, block_hash)` is, and it carries no assumption about
how the other side got there. This is a statement about the engine being
deterministic, which is what makes the value usable at all.
"""

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal

# Enough that a batched replay would have had to fold, so case 2 is not vacuous.
CHAIN_BLOCKS = 20

# Fork depth for case 3. Both sides are mined in isolation, so this is also how
# far the loser has to rewind.
FORK_BLOCKS = 5


class CtamCrossNodeTrunkIdentityTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 2
        self.setup_clean_chain = True

    def trunk_at_tip(self, node_index):
        """(height, block_hash, trunk_hash), once the commit for that node's tip
        has landed.

        The commit runs on the validation-interface worker, so a status read
        straight after a block arrives can still show the previous height.
        """
        node = self.nodes[node_index]
        self.wait_until(
            lambda: self.ctam_status(node_index)["bng_height"] == node.getblockcount())
        status = self.ctam_status(node_index)
        assert_equal(status["bng_block_hash"], node.getbestblockhash())
        return status["bng_height"], status["bng_block_hash"], status["trunk_hash"]

    def assert_nodes_agree(self, what):
        """Both nodes hold the same chain *and* report the same identity for it."""
        left = self.trunk_at_tip(0)
        right = self.trunk_at_tip(1)
        assert_equal(left, right)
        self.log.info("  %s: height %d, trunk_hash %s", what, left[0], left[2])
        return left

    def run_test(self):
        self.log.info("Both nodes start at S1: same genesis, so the same first commit")
        genesis = self.assert_nodes_agree("genesis")
        assert_equal(genesis[0], 0)

        self.log.info("Node 0 mines %d blocks; node 1 verifies them from the wire", CHAIN_BLOCKS)
        # One side spends its commits inside the mining loop, the other inside
        # ConnectBlock. Same blocks, same deltas, same number of commits -- so
        # the identity has to come out equal even though neither node ran the
        # other's code path.
        self.generate(self.nodes[0], CHAIN_BLOCKS)
        self.sync_blocks()
        mined = self.assert_nodes_agree("after node 0 mined")
        assert_equal(mined[0], CHAIN_BLOCKS)
        assert mined[2] != genesis[2], "committing blocks did not move the identity"

        self.log.info("Roles swap: node 1 mines, node 0 verifies")
        self.generate(self.nodes[1], 1)
        self.sync_blocks()
        swapped = self.assert_nodes_agree("after node 1 mined")
        assert_equal(swapped[0], CHAIN_BLOCKS + 1)

        self.log.info("Fork: each node mines %d blocks in isolation", FORK_BLOCKS)
        self.disconnect_nodes(0, 1)
        common = self.nodes[0].getbestblockhash()
        common_trunk_hash = swapped[2]

        # Node 1 gets the longer branch, so node 0 is the one that has to rewind.
        self.generate(self.nodes[0], FORK_BLOCKS, sync_fun=self.no_op)
        self.generate(self.nodes[1], FORK_BLOCKS + 1, sync_fun=self.no_op)
        loser_tip = self.nodes[0].getbestblockhash()
        winner_tip = self.nodes[1].getbestblockhash()
        assert loser_tip != winner_tip

        # Two different chains over the same parent: two different commit
        # sequences, so two different identities. Without this the convergence
        # below could pass by the trunks never having diverged at all.
        forked = (self.trunk_at_tip(0), self.trunk_at_tip(1))
        assert forked[0][2] != forked[1][2], (
            "two nodes on different chains report the same trunk identity")

        self.log.info("Reconnect: node 0 reorgs onto node 1's branch")
        self.connect_nodes(0, 1)
        self.sync_blocks()
        assert_equal(self.nodes[0].getbestblockhash(), winner_tip)

        # The claim. Node 0 committed FORK_BLOCKS blocks that are no longer on
        # its chain, rewound past them, and replayed the winner's. Node 1 only
        # ever mined the winner. If a rewind chained a new link instead of
        # restoring the recorded one, these could not be equal -- and no commit
        # cadence would make them equal, because node 0 made strictly more
        # trunk mutations than node 1 did.
        reorged = self.assert_nodes_agree("after node 0 reorged")
        assert_equal(reorged[0], CHAIN_BLOCKS + 1 + FORK_BLOCKS + 1)
        assert reorged[2] != common_trunk_hash, (
            "the reorged trunk reports the identity it had at the fork point")

        self.log.info("Extending the reorged chain keeps both nodes in step")
        self.generate(self.nodes[0], 1)
        self.sync_blocks()
        self.assert_nodes_agree("after extending past the reorg")

        self.log.info("Same chain, same identity, on every path that reaches it")


if __name__ == "__main__":
    CtamCrossNodeTrunkIdentityTest(__file__).main()
