#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""GIP-0003's two difficulty dials, retargeted at 1008-block boundaries.

The parent's median time past picks the dial a boundary moves: an even week
since the epoch retargets ``nBits``, an odd week ``nMajorWorkCtxSize``, and the
other dial stays frozen (``src/pow.cpp``). The node runs with
``-test=powretargeting`` and mines every block through its CTAM server, so each
memory step is a real resize of the server's state, read back from the header
the server connected.

The chain, as offsets from the regtest epoch, 150 s apart unless noted:

  * 1..1007 in week 0. Boundary 1008: ``nBits`` tightens 4x, ctx stays 27.
  * 1008 opens week 1. Boundaries 2016 and 3024: ctx 27 -> 28 -> 29.
  * 4031 lands two weeks after 3024. Boundary 4032: ctx 29 -> 28.
  * 4032..5039 fast again. Boundary 5040: ctx 28 -> 29.

Then the node refuses widths consensus does not schedule, the server holds a
fork that crosses 5040 at 27 beside the chain at 29 and the node keeps the
wider one, and ``-ctamverifychain`` reproduces every id against a wiped server.
"""

from test_framework.blocktools import create_block
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, assert_greater_than

from ctam_server_bootstrap import ctam_blocks, ctam_context  # noqa: E402 (path set by test_framework)

EPOCH = 1598880000                 # consensus.dual_pow_epoch on regtest
WEEK = 7 * 24 * 60 * 60            # consensus.dual_pow_week_seconds
INTERVAL = 1008                    # nPowTargetTimespan / nPowTargetSpacing
CTX_FLOOR = 27                     # BNG_MAJOR_WORK_CTX_SIZE_DEFAULT
POW_LIMIT_BITS = "207fffff"
# Under 2 * nPowTargetSpacing, so the min-difficulty rule never fires, and a
# 1007-block period lasts 151050 s: under half a week, the +1 threshold.
FAST = 150
# nMajorWorkCtxSize in a 119-byte header: after nNonce, nVersion, three
# 32-byte hashes, nTime and nBits.
CTX_OFFSET = 112


def header_ctx(header_hex):
    return int.from_bytes(bytes.fromhex(header_hex)[CTX_OFFSET:CTX_OFFSET + 2], "little")


class DualPowTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.extra_args = [["-test=powretargeting"]]
        self.rpc_timeout = 600

    def mine_block(self, timestamp):
        """Mine one block whose header time is exactly ``timestamp``."""
        node = self.nodes[0]
        node.setmocktime(timestamp)
        block_hash = self.generate(node, 1, sync_fun=self.no_op)[0]
        header = node.getblockheader(block_hash)
        assert_equal(header["time"], timestamp)
        return header

    def mine_to(self, height, first_time):
        """Mine FAST-spaced blocks from ``first_time`` up to ``height``; return their headers."""
        node = self.nodes[0]
        headers = []
        t = first_time
        while node.getblockcount() < height:
            headers.append(self.mine_block(t))
            t += FAST
        return headers

    def header_at(self, height):
        node = self.nodes[0]
        return node.getblockheader(node.getblockhash(height))

    def assert_server_width(self, header):
        """The server connected this block at the width the node scheduled for it."""
        context = ctam_context(self.ctam_url(0), header["hash"])
        assert context is not None, f"server lacks block {header['height']}"
        assert_equal(context["nHeight"], header["height"])
        assert_equal(header_ctx(context["header_hex"]), header["major_work_ctx_size"])

    def assert_period(self, headers, *, bits, ctx):
        for header in headers:
            assert_equal((header["bits"], header["major_work_ctx_size"]), (bits, ctx))

    def energy_boundary(self):
        self.log.info("Week 0: boundary 1008 tightens nBits 4x, ctx stays %d", CTX_FLOOR)
        genesis = self.header_at(0)
        assert_equal((genesis["bits"], genesis["major_work_ctx_size"]), (POW_LIMIT_BITS, CTX_FLOOR))

        week0 = self.mine_to(INTERVAL - 1, EPOCH + FAST)
        self.assert_period(week0, bits=POW_LIMIT_BITS, ctx=CTX_FLOOR)

        # Block 1008 opens week 1; its parent's median time past is still in week 0.
        boundary = self.mine_block(EPOCH + WEEK + FAST)
        assert_equal(boundary["major_work_ctx_size"], CTX_FLOOR)
        assert_greater_than(int(POW_LIMIT_BITS, 16), int(boundary["bits"], 16))
        assert_greater_than(boundary["difficulty"], genesis["difficulty"])
        self.assert_server_width(boundary)
        return boundary["bits"]

    def memory_boundary(self, height, first_time, *, bits, ctx_before, ctx_after):
        """Mine the period before ``height`` from ``first_time``, then the boundary block."""
        period = self.mine_to(height - 1, first_time)
        self.assert_period(period, bits=bits, ctx=ctx_before)
        boundary = self.mine_block(period[-1]["time"] + FAST if period else first_time)
        assert_equal(boundary["height"], height)
        assert_equal((boundary["bits"], boundary["major_work_ctx_size"]), (bits, ctx_after))
        self.assert_server_width(self.header_at(height - 1))
        self.assert_server_width(boundary)
        return boundary

    def memory_weeks(self, bits):
        self.log.info("Week 1: boundaries 2016 and 3024 raise ctx 27 -> 28 -> 29, nBits frozen")
        b2016 = self.memory_boundary(2 * INTERVAL, self.header_at(INTERVAL)["time"] + FAST,
                                     bits=bits, ctx_before=CTX_FLOOR, ctx_after=28)
        b3024 = self.memory_boundary(3 * INTERVAL, b2016["time"] + FAST,
                                     bits=bits, ctx_before=28, ctx_after=29)

        self.log.info("Boundary 4032: a period of two weeks shrinks ctx 29 -> 28")
        self.assert_period(self.mine_to(4 * INTERVAL - 2, b3024["time"] + FAST), bits=bits, ctx=29)
        late = self.mine_block(b3024["time"] + 2 * WEEK)
        assert_equal((late["height"], late["major_work_ctx_size"]), (4 * INTERVAL - 1, 29))
        b4032 = self.memory_boundary(4 * INTERVAL, late["time"] + FAST,
                                     bits=bits, ctx_before=29, ctx_after=28)

        self.log.info("Boundary 5040: a fast period regrows ctx 28 -> 29")
        self.assert_period(self.mine_to(5 * INTERVAL - 1, b4032["time"] + FAST), bits=bits, ctx=28)
        self.refuse_unscheduled_widths()
        self.memory_boundary(5 * INTERVAL, self.header_at(5 * INTERVAL - 1)["time"] + FAST,
                             bits=bits, ctx_before=28, ctx_after=29)

    def refuse_unscheduled_widths(self):
        """At boundary 5040 the server would take 27, 28 or 29; consensus takes only 29."""
        self.log.info("Boundary 5040: the node refuses every width but the scheduled one")
        node = self.nodes[0]
        node.setmocktime(self.header_at(node.getblockcount())["time"] + FAST)
        template = node.getblocktemplate({"rules": ["segwit"]})
        assert_equal((template["height"], template["major_work_ctx_size"]), (5 * INTERVAL, 29))

        for ctx in (27, 28, 30):
            block = create_block(tmpl=template)
            block.nMajorWorkCtxSize = ctx
            assert_equal(node.submitblock(block.serialize().hex()), "bad-ctam-major")

        below_floor = create_block(tmpl=template)
        below_floor.nMajorWorkCtxSize = CTX_FLOOR - 1
        assert_equal(node.submitblock(below_floor.serialize().hex()), "bad-major-work-ctx-size")

        # The header's height claim is checked against the connected parent's.
        for claimed in (template["height"] + 1, template["height"] - 1, 0, 0xFFFFFFFF):
            block = create_block(tmpl=template)
            block.nHeight = claimed
            assert_equal(node.submitblock(block.serialize().hex()), "bad-height")
        assert_equal(node.getblockcount(), 5 * INTERVAL - 1)

    def fork_across_boundary(self):
        """A fork whose period runs two weeks crosses 5040 at 27; the chain at 29 has more work."""
        self.log.info("Fork at 5039: the same boundary crossed at 27 beside the chain at 29")
        node = self.nodes[0]
        main_tip = node.getbestblockhash()
        main_5039 = node.getblockhash(5 * INTERVAL - 1)
        period_first = self.header_at(4 * INTERVAL)

        node.invalidateblock(main_5039)
        late = self.mine_block(period_first["time"] + 2 * WEEK)
        fork = self.mine_block(late["time"] + FAST)
        assert_equal((fork["height"], fork["major_work_ctx_size"]), (5 * INTERVAL, 27))
        self.assert_server_width(fork)

        tips = ctam_blocks(self.ctam_url(0))["tips"]
        for tip in (main_tip, fork["hash"]):
            assert {"hash": tip, "nHeight": 5 * INTERVAL} in tips, tips

        node.reconsiderblock(main_5039)
        assert_equal(node.getbestblockhash(), main_tip)
        assert_greater_than(int(node.getblockheader(main_tip)["chainwork"], 16), int(fork["chainwork"], 16))

    def verify_chain_on_wiped_server(self):
        self.log.info("-ctamverifychain on a wiped server reproduces every id through every resize")
        node = self.nodes[0]
        height = node.getblockcount()
        ids = [node.getblockhash(h) for h in range(height + 1)]

        self.stop_node(0)
        self.stop_ctam_server(0, wipe_state=True)
        self.start_ctam_server_for(0)
        assert_equal(ctam_blocks(self.ctam_url(0))["blocks"], 1)

        with node.assert_debug_log(
            [f"CTAM full-chain replay re-proved the active chain: {height} block(s) rebuilt and re-proved"],
            timeout=60,
        ):
            self.start_node(0, self.extra_args[0] + ["-ctamverifychain"])

        assert_equal([node.getblockhash(h) for h in range(height + 1)], ids)
        for h in range(INTERVAL, height + 1, INTERVAL):
            self.assert_server_width(self.header_at(h))

        tip = self.header_at(height)
        mined = self.mine_block(tip["time"] + FAST)
        assert_equal((mined["height"], mined["major_work_ctx_size"]), (height + 1, 29))

    def run_test(self):
        self.assert_ctam_at_genesis(0)
        bits = self.energy_boundary()
        self.memory_weeks(bits)
        self.fork_across_boundary()
        self.verify_chain_on_wiped_server()


if __name__ == "__main__":
    DualPowTest(__file__).main()
