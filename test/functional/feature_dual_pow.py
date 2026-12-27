#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""GIP-0003's two difficulty dials, retargeted at epoch boundaries.

The parent's median time past picks the dial a boundary moves: an even week
since the epoch retargets ``nBits``, an odd week ``nMajorWorkCtxSize``, and the
other dial stays frozen (``src/pow.cpp``). The node runs with
``-test=powretargeting`` and mines every block through its CTAM server, so each
memory step is a real resize of the server's state, read back from the header
the server connected.

``--epochblocks=N`` sets the epoch, ``-test=epochblocks=N`` on the node and
``--epoch N`` on its server (default 1008). A week is N block spacings. The
chain, as offsets from the regtest epoch, 150 s apart unless noted:

  * 1..N-1 in week 0. Boundary N: ``nBits`` tightens 4x, ctx stays 27.
  * N opens week 1. Boundaries 2N and 3N: ctx 27 -> 28 -> 29.
  * 4N-1 lands two weeks after 3N. Boundary 4N: ctx 29 -> 28.
  * 4N..5N-1 fast again. Boundary 5N: ctx 28 -> 29.

Then the node refuses widths consensus does not schedule, the server holds a
fork that crosses 5N at 27 beside the chain at 29 and the node keeps the
wider one, and ``-ctamverifychain`` reproduces every id against a wiped server.
"""

from test_framework.blocktools import create_block
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, assert_greater_than

from ctam_server_bootstrap import ctam_blocks, ctam_context  # noqa: E402 (path set by test_framework)

EPOCH = 1598880000                 # consensus.dual_pow_epoch on regtest
SPACING = 600                      # consensus.nPowTargetSpacing
CTX_FLOOR = 27                     # BNG_MAJOR_WORK_CTX_SIZE_DEFAULT
POW_LIMIT_BITS = "207fffff"
# Under 2 * nPowTargetSpacing, so the min-difficulty rule never fires, and an
# (N-1)-block period lasts under a quarter of a week: past the +1 threshold of
# half, and clamped to the 4x energy step.
FAST = 150
# nMajorWorkCtxSize in a 119-byte header: after nNonce, nVersion, three
# 32-byte hashes, nTime and nBits.
CTX_OFFSET = 112


def header_ctx(header_hex):
    return int.from_bytes(bytes.fromhex(header_hex)[CTX_OFFSET:CTX_OFFSET + 2], "little")


class DualPowTest(BitcoinTestFramework):
    def add_options(self, parser):
        parser.add_argument("--epochblocks", dest="epoch_blocks", type=int, default=1008,
                            help="blocks per epoch: 1008, or a multiple of 6 from 12 (default: 1008)")

    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.interval = self.options.epoch_blocks     # DifficultyAdjustmentInterval()
        self.week = self.interval * SPACING           # consensus.dual_pow_week_seconds
        # 1008 is every network's own epoch, so it runs the node and the server unconfigured.
        self.epoch_blocks = None if self.interval == 1008 else self.interval
        self.extra_args = [["-test=powretargeting"]]
        self.rpc_timeout = 600

    def mine_block(self, timestamp):
        """Mine one block whose header time is exactly ``timestamp``."""
        node = self.nodes[0]
        node.setmocktime(timestamp)
        ahead = node.getmininginfo()["next"]
        block_hash = self.generate(node, 1, sync_fun=self.no_op)[0]
        header = node.getblockheader(block_hash)
        assert_equal(header["time"], timestamp)
        # getmininginfo announced this block's work requirement, boundaries included.
        for key in ("height", "bits", "target", "difficulty", "major_work_ctx_size"):
            assert_equal(ahead[key], header[key])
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
        self.log.info("Week 0: boundary %d tightens nBits 4x, ctx stays %d", self.interval, CTX_FLOOR)
        genesis = self.header_at(0)
        assert_equal((genesis["bits"], genesis["major_work_ctx_size"]), (POW_LIMIT_BITS, CTX_FLOOR))

        week0 = self.mine_to(self.interval - 1, EPOCH + FAST)
        self.assert_period(week0, bits=POW_LIMIT_BITS, ctx=CTX_FLOOR)

        # Block N opens week 1; its parent's median time past is still in week 0.
        boundary = self.mine_block(EPOCH + self.week + FAST)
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
        n = self.interval
        self.log.info("Week 1: boundaries %d and %d raise ctx 27 -> 28 -> 29, nBits frozen", 2 * n, 3 * n)
        b2n = self.memory_boundary(2 * self.interval, self.header_at(self.interval)["time"] + FAST,
                                     bits=bits, ctx_before=CTX_FLOOR, ctx_after=28)
        b3n = self.memory_boundary(3 * self.interval, b2n["time"] + FAST,
                                     bits=bits, ctx_before=28, ctx_after=29)

        self.log.info("Boundary %d: a period of two weeks shrinks ctx 29 -> 28", 4 * n)
        self.assert_period(self.mine_to(4 * self.interval - 2, b3n["time"] + FAST), bits=bits, ctx=29)
        late = self.mine_block(b3n["time"] + 2 * self.week)
        assert_equal((late["height"], late["major_work_ctx_size"]), (4 * self.interval - 1, 29))
        b4n = self.memory_boundary(4 * self.interval, late["time"] + FAST,
                                     bits=bits, ctx_before=29, ctx_after=28)

        self.log.info("Boundary %d: a fast period regrows ctx 28 -> 29", 5 * n)
        self.assert_period(self.mine_to(5 * self.interval - 1, b4n["time"] + FAST), bits=bits, ctx=28)
        self.refuse_unscheduled_widths()
        self.memory_boundary(5 * self.interval, self.header_at(5 * self.interval - 1)["time"] + FAST,
                             bits=bits, ctx_before=28, ctx_after=29)

    def refuse_unscheduled_widths(self):
        """At boundary 5N the server would take 27, 28 or 29; consensus takes only 29."""
        self.log.info("Boundary %d: the node refuses every width but the scheduled one", 5 * self.interval)
        node = self.nodes[0]
        node.setmocktime(self.header_at(node.getblockcount())["time"] + FAST)
        template = node.getblocktemplate({"rules": ["segwit"]})
        assert_equal((template["height"], template["major_work_ctx_size"]), (5 * self.interval, 29))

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
        assert_equal(node.getblockcount(), 5 * self.interval - 1)

    def fork_across_boundary(self):
        """A fork whose period runs two weeks crosses 5N at 27; the chain at 29 has more work."""
        self.log.info("Fork at %d: the same boundary crossed at 27 beside the chain at 29", 5 * self.interval - 1)
        node = self.nodes[0]
        main_tip = node.getbestblockhash()
        main_last = node.getblockhash(5 * self.interval - 1)
        period_first = self.header_at(4 * self.interval)

        node.invalidateblock(main_last)
        late = self.mine_block(period_first["time"] + 2 * self.week)
        fork = self.mine_block(late["time"] + FAST)
        assert_equal((fork["height"], fork["major_work_ctx_size"]), (5 * self.interval, 27))
        self.assert_server_width(fork)

        tips = ctam_blocks(self.ctam_url(0))["tips"]
        for tip in (main_tip, fork["hash"]):
            assert {"hash": tip, "nHeight": 5 * self.interval} in tips, tips

        node.reconsiderblock(main_last)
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
        for h in range(self.interval, height + 1, self.interval):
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
