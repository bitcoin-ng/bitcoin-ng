#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test which header-batch faults get a peer punished, and which do not.

GIP-0003 puts `nHeight` in the BNG header. It is a *claim*: a peer may put
anything there. Three rules follow, and the difference between them is the
whole point of this test.

  **Punish: claimed heights that do not count up by one.** A batch whose own
  heights contradict each other is wrong whatever it turns out to connect to,
  so we can judge it from the batch alone and it is safe to act on. This is the
  one claimed-height check that may punish
  (`spec/04-header-format.md` section 6).

  **Do not punish: a batch we cannot attach to anything we hold.** A block's id
  is the CTA-SHA256 digest of its header replayed against its parent's CTAM
  state, so with no parent there is no id, and nothing about the batch can be
  checked. Not knowing the ancestry is not evidence against the peer -- far more
  often it means the peer knows something we do not. We ask for the missing
  ancestry with `getheaders` and drop the batch (`spec/07-p2p-headers.md`).
  Banning here is what would let an attacker get honest peers banned.

  **Punish: a batch that attaches and then breaks.** When the first header's
  parent is one we hold, the node derives each header's id in turn, so a later
  header naming a parent that is not the header before it is found
  (`prev-blk-not-found`). The sender built that batch; no third party can make
  an honest peer send it.

Nothing in this file computes a block id. Before a batch attaches, the node
cannot check that its headers link to each other by hash --
`CheckHeaderHeightsAreConsecutive()` in `src/net_processing.cpp` looks at the
claimed heights and nothing else.

The node runs with noban on the test connection so that a punished peer is not
disconnected. That keeps one peer for the whole test and makes the assertion the
thing actually at issue -- whether `Misbehaving` is reached at all -- rather than
the disconnect that would follow it.
"""

import time

from test_framework.blocktools import REGTEST_N_BITS
from test_framework.messages import (
    CBlockHeader,
    from_hex,
    msg_headers,
)
from test_framework.p2p import P2PInterface
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal

MISBEHAVING_NONCONSECUTIVE = ["Misbehaving", "non-continuous headers sequence"]
MISBEHAVING_BROKEN_LINK = ["prev-blk-not-found", "Misbehaving", "invalid header received"]
MISBEHAVING_ANY = ["Misbehaving"]

# Longer than HEADERS_RESPONSE_TIME (2 min) in src/net_processing.cpp, which is
# how long MaybeSendGetHeaders() suppresses a second getheaders to one peer.
GETHEADERS_COOLDOWN = 3 * 60

# A parent no chain has. Its value is arbitrary: the node cannot check that a
# batch links together by hash, so the only thing that matters is that this is
# not a block we hold.
UNKNOWN_PARENT = 0xdead_beef_dead_beef_dead_beef_dead_beef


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

    def unattachable_headers(self, count, first_height):
        """A batch with consecutive claimed heights that hangs off nothing.

        `hashPrevBlock` is left at a value nobody has for every header, rather
        than chained: the node has no way to derive one header's id from its
        bytes, so it cannot check linkage and never looks. What makes this batch
        internally consistent, as far as the node is concerned, is the heights.
        """
        headers = []
        for i in range(count):
            header = CBlockHeader()
            header.nVersion = 4
            header.hashPrevBlock = UNKNOWN_PARENT
            header.hashMerkleRoot = i + 1
            header.nTime = 1598880000 + i
            header.nBits = REGTEST_N_BITS
            header.nHeight = first_height + i
            header.nNonce = i
            headers.append(header)
        return headers

    def test_nonconsecutive_heights_are_punished(self, peer):
        self.log.info("A batch whose claimed heights are not consecutive is punished")
        node = self.nodes[0]

        # Control: the node's own headers claim consecutive heights.
        with node.assert_debug_log([], unexpected_msgs=MISBEHAVING_NONCONSECUTIVE):
            peer.send_and_ping(msg_headers(self.chain_headers(10)))

        # Restating the last header's height is the smallest possible break: one
        # field, on a batch that is otherwise the node's own chain.
        tip_height = node.getblockcount()
        for bad_claim in (tip_height + 1, tip_height - 1, 0, 0xFFFFFFFF):
            broken = self.chain_headers(10)
            assert_equal(broken[-1].nHeight, tip_height)
            broken[-1].nHeight = bad_claim
            with node.assert_debug_log(expected_msgs=MISBEHAVING_NONCONSECUTIVE):
                peer.send_and_ping(msg_headers(broken))

        # UINT32_MAX followed by 0 must not wrap into "consecutive" on the way
        # to being rejected: the comparison is done in 64-bit.
        wrapping = self.chain_headers(2)
        wrapping[0].nHeight = 0xFFFFFFFF
        wrapping[1].nHeight = 0
        with node.assert_debug_log(expected_msgs=MISBEHAVING_NONCONSECUTIVE):
            peer.send_and_ping(msg_headers(wrapping))

        assert_equal(node.getblockcount(), tip_height)

    def test_unattachable_batch_is_ignored_not_punished(self, peer):
        self.log.info("A batch we cannot attach is ignored, and the peer is not punished")
        node = self.nodes[0]
        tip_height = node.getblockcount()

        # Claim heights far outside the tip's current retarget period. That is
        # what makes this test exercise one path rather than two: with no parent
        # and no period to measure against, the work prefilter has nothing to
        # test the batch on and passes it straight through to the unconnecting
        # path, instead of dropping it earlier as a cannot-tell.
        headers = self.unattachable_headers(8, first_height=500_000)

        # Get out from under the getheaders rate limit so the request below is
        # the node's answer to this batch and not a coincidence of timing.
        node.setmocktime(int(time.time()) + GETHEADERS_COOLDOWN)
        peer.last_message.pop("getheaders", None)

        with node.assert_debug_log([], unexpected_msgs=MISBEHAVING_ANY):
            peer.send_and_ping(msg_headers(headers))

        # Ignored, not held against the peer: still connected, nothing stored,
        # and the node asks for the ancestry it is missing rather than assuming
        # bad faith. That request is the reason not punishing is right.
        assert peer.is_connected
        assert_equal(node.getblockcount(), tip_height)
        peer.wait_for_getheaders()

    def test_nonconsecutive_heights_are_punished_even_when_unattachable(self, peer):
        self.log.info("Self-contradiction is punished whether or not the batch could attach")
        node = self.nodes[0]
        tip_height = node.getblockcount()

        # The two rules meet here. This batch is both unattachable (which alone
        # would be ignored) and self-contradictory (which alone would be
        # punished). The heights are checked before the parent is looked up, so
        # the contradiction decides it: being unable to place a batch is never a
        # licence to send us a broken one.
        headers = self.unattachable_headers(8, first_height=500_000)
        headers[4].nHeight += 7

        with node.assert_debug_log(expected_msgs=MISBEHAVING_NONCONSECUTIVE):
            peer.send_and_ping(msg_headers(headers))

        assert_equal(node.getblockcount(), tip_height)

    def test_attached_batch_with_broken_link_is_punished(self, peer):
        self.log.info("A batch that attaches and then names an unknown parent is punished")
        node = self.nodes[0]
        tip_height = node.getblockcount()

        # The node's own top two headers, then one more that claims the next
        # height but hangs off a parent nobody has. The batch attaches, its
        # heights count up by one, and only the hash link is broken.
        headers = self.chain_headers(2)
        stray = from_hex(CBlockHeader(), headers[-1].serialize().hex())
        stray.hashPrevBlock = UNKNOWN_PARENT
        stray.nHeight = tip_height + 1
        stray.nTime += 1
        headers.append(stray)

        with node.assert_debug_log(expected_msgs=MISBEHAVING_BROKEN_LINK):
            peer.send_and_ping(msg_headers(headers))

        assert_equal(node.getblockcount(), tip_height)

    def run_test(self):
        self.generate(self.nodes[0], 10)
        peer = self.nodes[0].add_p2p_connection(P2PInterface())
        self.test_nonconsecutive_heights_are_punished(peer)
        self.test_unattachable_batch_is_ignored_not_punished(peer)
        self.test_nonconsecutive_heights_are_punished_even_when_unattachable(peer)
        self.test_attached_batch_with_broken_link_is_punished(peer)


if __name__ == '__main__':
    P2PHeaderHeightClaimsTest(__file__).main()
