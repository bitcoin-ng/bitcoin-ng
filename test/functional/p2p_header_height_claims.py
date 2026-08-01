#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test how a peer's claimed header heights are, and are not, acted on.

GIP-0003 adds `nHeight` to the BNG header. The value is a *claim*: a peer can
put anything in it. This test covers the two P2P uses and, crucially, the
difference in how a failure of each is treated. See
doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/add-block-height-into-header.md
§5.2.

  §5.2a - intra-batch consecutiveness is a hard local check. A batch whose
  claimed heights do not count up by one contradicts itself whatever it
  connects to, so the peer is punished, exactly as for the existing hash-link
  continuity requirement.

  §5.2b - a claimed height may select which of our own trusted work-requirement
  tuples to measure an unconnectable batch against, but a failure there is a
  *cannot tell*, not evidence of misbehaviour: banning on it would let an
  attacker get honest peers banned by feeding them mis-stated heights.

The node runs with noban on the test connection so a punished peer is not
disconnected. That keeps one peer for the whole test and makes the assertion
the thing actually at issue - whether `Misbehaving` is reached at all - rather
than the disconnect that would follow it.
"""

from test_framework.blocktools import REGTEST_N_BITS
from test_framework.messages import (
    CBlockHeader,
    from_hex,
    msg_headers,
)
from test_framework.p2p import P2PInterface
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal

MISBEHAVING_NONCONTINUOUS = ["Misbehaving", "non-continuous headers sequence"]
MISBEHAVING_ANY = ["Misbehaving"]


class P2PHeaderHeightClaimsTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.extra_args = [["-whitelist=noban@127.0.0.1"]]

    def chain_headers(self, count):
        """The node's own headers for the top `count` blocks, tip last."""
        node = self.nodes[0]
        tip_height = node.getblockcount()
        return [from_hex(CBlockHeader(), node.getblockheader(node.getblockhash(h), False))
                for h in range(tip_height - count + 1, tip_height + 1)]

    def test_consecutive_heights_required(self, peer):
        self.log.info("A batch whose claimed heights are not consecutive is punished")
        node = self.nodes[0]

        # Control: the node's own headers claim consecutive heights.
        with node.assert_debug_log([], unexpected_msgs=MISBEHAVING_NONCONTINUOUS):
            peer.send_and_ping(msg_headers(self.chain_headers(10)))

        # Restating the last header's height breaks the height chain without
        # touching the hash chain: nothing links to the final header, so this
        # isolates the new check from the pre-existing hashPrevBlock one.
        tip_height = node.getblockcount()
        for bad_claim in (tip_height + 1, tip_height - 1, 0, 0xFFFFFFFF):
            broken = self.chain_headers(10)
            assert_equal(broken[-1].nHeight, tip_height)
            broken[-1].nHeight = bad_claim
            with node.assert_debug_log(expected_msgs=MISBEHAVING_NONCONTINUOUS):
                peer.send_and_ping(msg_headers(broken))

        # A first header claiming UINT32_MAX followed by one claiming 0 must be
        # rejected, and must not wrap into "consecutive" on the way there: the
        # check is evaluated in 64-bit. Nothing may be sized from either claim,
        # so a batch spanning the whole uint32_t range is simply rejected.
        wrapping = self.chain_headers(2)
        wrapping[0].nHeight = 0xFFFFFFFF
        wrapping[1].nHeight = 0
        with node.assert_debug_log(expected_msgs=MISBEHAVING_NONCONTINUOUS):
            peer.send_and_ping(msg_headers(wrapping))

        assert_equal(node.getblockcount(), tip_height)

    def test_shifted_but_consistent_claim_is_not_punished(self, peer):
        self.log.info("An unconnectable batch with internally consistent heights is not punished")
        node = self.nodes[0]
        tip_height = node.getblockcount()

        # Internally consistent, uniformly shifted, and connecting to a block
        # we do not have. The claim may only pick which of our tuples to test
        # this against; being unable to place the batch is never the peer's
        # fault, so nothing here may reach Misbehaving().
        headers = []
        prev = 0xdead_beef_dead_beef_dead_beef_dead_beef
        for i in range(8):
            header = CBlockHeader()
            header.nVersion = 4
            header.hashPrevBlock = prev
            header.hashMerkleRoot = i + 1
            header.nTime = 1598880000 + i
            header.nBits = REGTEST_N_BITS
            header.nHeight = 500_000 + i
            header.nNonce = i
            headers.append(header)
            prev = header.hash_int

        with node.assert_debug_log([], unexpected_msgs=MISBEHAVING_ANY):
            peer.send_and_ping(msg_headers(headers))
        # Still connected, and the batch changed nothing.
        assert peer.is_connected
        assert_equal(node.getblockcount(), tip_height)

    def run_test(self):
        self.generate(self.nodes[0], 10)
        peer = self.nodes[0].add_p2p_connection(P2PInterface())
        self.test_consecutive_heights_required(peer)
        self.test_shifted_but_consistent_claim_is_not_punished(peer)


if __name__ == '__main__':
    P2PHeaderHeightClaimsTest(__file__).main()
