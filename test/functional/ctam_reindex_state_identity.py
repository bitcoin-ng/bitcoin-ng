#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""What survives a reindex: block identity does, trunk identity does not.

A `-reindex` re-derives every block id by replaying the chain through CTAM
(`CtamChainRebuild`). The question this test exists to answer is whether the
rebuilt trunk is the *same state* the original sync left behind, or merely one
the node is willing to accept.

The answer is more interesting than either option, and it is the reason this
test is written down rather than left as a one-off experiment:

- **Block ids are identical.** Same chain, same tip, same work. That is the
  consensus-relevant property and it holds.
- **`trunk_hash` is different**, and *correctly so*. It chains one link per
  **commit**, over a digest of the delta that commit applied (CTAM-0008 §2). A
  normal sync commits once per block via `CommitConnectedBlock`; a rebuild
  batches, committing N blocks in far fewer commits. Two different mutation
  histories that leave byte-identical trunks therefore get different
  identities — which is precisely what a chained delta hash is *for*, and what
  a hash of the resulting state could not do.

**Consequence, and it qualifies a claim made upstream.** CTAM-0008 lists
"cross-node agreement: two CTAM instances that replayed the same chain must
report the same `trunk_hash`". That holds only when both replayed with the same
*commit cadence*. A reindexed node and a normally-synced node hold the same
chain, the same block ids and the same trunk bits, and report different
`trunk_hash` values. BNG must therefore never compare `trunk_hash` **across**
nodes, or against a value recorded before a reindex, to decide whether two
nodes agree — `(height, block_hash)` remains the only cross-node identity.

**What this leaves open.** Because of the above, `trunk_hash` cannot answer "did
the rebuild reproduce the same trunk state?". Nothing currently can: CTAM
deliberately exposes no digest of the trunk bits, on cost grounds (2^context_size
bits, 16 MiB at the floor). See
doc/bng/gip/GIP-0003-dual-mining-difficulty/tests/trunk-hash-test-reaudit.md §3.1.
"""

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal

# Enough commits that the rebuild has to batch, few enough to stay cheap.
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

        self.log.info("A fresh node's CTAM server is at the initial trunk state S0")
        # Computed from chainparams rather than taken on faith. Because the seed
        # blob digest and the blob-vs-zeros fill are S0 inputs, this also proves
        # the server is configured for *this network*.
        self.assert_ctam_initial_state(0)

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
        self.restart_node(0, extra_args=["-reindex"])

        self.log.info("Block identity survives: same tip, same id at every height")
        assert_equal(node.getblockcount(), CHAIN_BLOCKS)
        assert_equal(node.getbestblockhash(), tip_hash)
        assert_equal([node.getblockhash(h) for h in range(CHAIN_BLOCKS + 1)], ids_before)

        rebuilt_height, trunk_hash_after = self.trunk_at_tip()
        assert_equal(rebuilt_height, CHAIN_BLOCKS)

        self.log.info("Trunk identity does not survive, and that is correct")
        # A rebuild batches its commits; the original sync committed once per
        # block. trunk_hash chains one link per commit over a digest of that
        # commit's delta, so the two histories cannot produce the same value
        # even though they produce the same trunk bits and the same block ids.
        #
        # If this assertion ever *fails* -- the hashes matching -- the rebuild's
        # commit cadence has changed to one-per-block. That is a legitimate thing
        # to do, but it is a cost change worth noticing deliberately rather than
        # discovering here, so the test says so instead of quietly passing.
        assert trunk_hash_after != trunk_hash_before, (
            "the reindexed trunk reports the same identity as the original sync. That is only "
            "possible if the rebuild now commits once per block, matching the sync's cadence -- "
            "which changes the cost of a reindex. Confirm that is intended, then update this test "
            "and the 'cross-node agreement' qualification in "
            "doc/bng/gip/GIP-0003-dual-mining-difficulty/tests/trunk-hash-test-reaudit.md."
        )

        self.log.info("The rebuilt trunk still chains normally: mine on top of it")
        self.generate(node, 1)
        extended_height, extended_hash = self.trunk_at_tip()
        assert_equal(extended_height, CHAIN_BLOCKS + 1)
        assert extended_hash != trunk_hash_after, (
            "committing a block did not move the trunk identity"
        )

        self.log.info("Block identity survived; trunk identity did not, as designed")


if __name__ == "__main__":
    CtamReindexStateIdentityTest(__file__).main()
