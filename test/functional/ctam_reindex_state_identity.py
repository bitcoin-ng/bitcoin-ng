#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""What survives a reindex: block identity and trunk identity both do.

A `-reindex` re-derives every block id by replaying the chain through CTAM
(`CtamChainRebuild`). This test establishes that the rebuilt trunk is the same
state the original sync left behind, by both measures the node has:

- **Block ids are identical.** Same chain, same tip, same work at every height.
- **`trunk_hash` is identical.** It chains one link per **commit**, over a
  digest of the delta that commit applied (CTAM-0008 §2). Both paths commit one
  block at a time -- mining commits the winning overlay, the rebuild commits on
  every `Accept` -- so both fold the same number of links over the same
  per-block deltas and land on the same value.

That second one is what makes `trunk_hash` usable across nodes. CTAM-0008 lists
"cross-node agreement: two CTAM instances that replayed the same chain must
report the same `trunk_hash`", and it holds because BNG has exactly one commit
cadence. A reindexed node and a normally-synced node holding the same chain are
comparable by identity, not only by `(height, block_hash)`.

The equality rests on that cadence and on nothing else, which is why this test
asserts it rather than settling for matching block ids: folding several blocks
into one commit reproduces the same trunk *bits* and the same ids while
producing a different identity. See
doc/bng/gip/GIP-0003-dual-mining-difficulty/architecture/16-trunk-hash-and-overlays.md.
"""

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal

# Long enough that a batched rebuild would have had to fold several blocks into
# one commit, so the equality below is not vacuous.
CHAIN_BLOCKS = 30


class CtamReindexStateIdentityTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True

    def trunk_at_tip(self):
        """(height, trunk_hash), once the commit for the current tip has landed.

        The commit runs on the validation-interface worker, so a status read
        straight after `generate` can still show the previous height. Waiting on
        the height and *then* reading the hash keeps the pair consistent.
        """
        node = self.nodes[0]
        self.wait_until(
            lambda: self.ctam_status(0)["bng_height"] == node.getblockcount())
        status = self.ctam_status(0)
        assert_equal(status["bng_block_hash"], node.getbestblockhash())
        return status["bng_height"], status["trunk_hash"]

    def run_test(self):
        node = self.nodes[0]

        self.log.info("Before mining, the trunk holds S1: genesis committed, nothing else")
        # Not S0. A clean-chain node connects genesis during init, and the
        # startup alignment to the active tip commits it (CommitCtamGenesis in
        # src/node/ctam_sync.cpp), so the trunk is one commit along before the
        # first RPC returns. No test mines genesis: its id is a chainparams
        # constant that CTAM re-derives and checks against.
        self.assert_ctam_at_genesis(0)

        self.log.info("Mine %d blocks one at a time, recording every trunk state", CHAIN_BLOCKS)
        per_height = {}
        for _ in range(CHAIN_BLOCKS):
            self.generate(node, 1)
            height, trunk_hash = self.trunk_at_tip()
            per_height[height] = trunk_hash

        assert_equal(node.getblockcount(), CHAIN_BLOCKS)
        assert_equal(len(per_height), CHAIN_BLOCKS)

        # The identity moves on every commit and never repeats. Without this the
        # comparisons below could pass vacuously.
        assert_equal(len(set(per_height.values())), CHAIN_BLOCKS)

        tip_hash = node.getbestblockhash()
        ids_before = [node.getblockhash(h) for h in range(CHAIN_BLOCKS + 1)]
        trunk_hash_before = per_height[CHAIN_BLOCKS]

        self.log.info("Reindex: every block id is re-derived through CTAM from scratch")
        # The rebuild resets the trunk to S0 and re-commits genesis before
        # replaying height 1 onward, so this reruns the whole history instead of
        # fast-forwarding from what the trunk already held. That pass through S0
        # is not observable from here: it happens on the initload thread while
        # the node is still starting.
        self.restart_node(0, extra_args=["-reindex"])

        self.log.info("Block identity survives: same tip, same id at every height")
        assert_equal(node.getblockcount(), CHAIN_BLOCKS)
        assert_equal(node.getbestblockhash(), tip_hash)
        assert_equal([node.getblockhash(h) for h in range(CHAIN_BLOCKS + 1)], ids_before)

        rebuilt_height, trunk_hash_after = self.trunk_at_tip()
        assert_equal(rebuilt_height, CHAIN_BLOCKS)

        self.log.info("Trunk identity survives too: the rebuild committed at the same cadence")
        assert_equal(trunk_hash_after, trunk_hash_before)

        self.log.info("The rebuilt trunk still chains normally: mine on top of it")
        self.generate(node, 1)
        extended_height, extended_hash = self.trunk_at_tip()
        assert_equal(extended_height, CHAIN_BLOCKS + 1)
        assert extended_hash != trunk_hash_after, (
            "committing a block did not move the trunk identity"
        )

        self.log.info("Block identity and trunk identity both survived a full rebuild")


if __name__ == "__main__":
    CtamReindexStateIdentityTest(__file__).main()
