#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""GIP-0003 dual proof-of-work retargeting under a rising hash rate.

GIP-0003 splits difficulty into two dimensions that are retargeted on
*alternating* weeks, selected by the parent block's median time past:

  * ENERGY weeks retarget the header ``nBits`` (SHA256d energy difficulty).
  * MEMORY weeks retarget ``nMajorWorkCtxSize`` (the CTAM major-work context
    size exponent).

Only one dimension moves per retarget interval; the other is frozen. This
functional test drives a regtest chain with block timestamps that mimic a
steadily *increasing* hash rate (blocks arriving much faster than the target
spacing) and asserts that:

  * during an ENERGY week the energy difficulty rises while the context size
    stays pinned at its default, and
  * during a MEMORY week the context size rises while the energy ``nBits``
    stays frozen.

The node runs with ``-ctammining=0`` so blocks are produced with the legacy
SHA256d solver and no external CTAM REST daemon is required; the GIP-0003
retargeting math in ``ContextualCheckBlockHeader`` is still fully enforced.
"""

from __future__ import annotations

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import (
    assert_equal,
    assert_greater_than,
)

# Consensus constants mirrored from the regtest chainparams (see
# src/kernel/chainparams.cpp) and src/primitives/block.h. Keep these in sync if
# the regtest GIP-0003 schedule ever changes.
DUAL_POW_EPOCH = 1598880000            # regtest genesis time; start of week one (energy)
DUAL_POW_WEEK_SECONDS = 8 * 10 * 60    # 4800s: two retarget periods per week
RETARGET_INTERVAL = 4                  # nPowTargetTimespan / nPowTargetSpacing
TARGET_SPACING = 10 * 60               # 600s
CTX_SIZE_DEFAULT = 27                  # BNG_MAJOR_WORK_CTX_SIZE_DEFAULT

# A block cadence well below the target spacing emulates a growing hash rate:
# each retarget interval comes in far faster than scheduled, driving both
# difficulty dimensions upward by the maximum clamped step.
FAST_SPACING = 60                      # 10x faster than TARGET_SPACING


class Gip0003DualPowTest(BitcoinTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1
        # Disable the CTAM REST mining backend: use the legacy SHA256d solver so
        # the test is self-contained, while consensus still enforces GIP-0003.
        self.extra_args = [["-ctammining=0"]]

    def mine_block(self, timestamp):
        """Mine a single block whose header time is exactly ``timestamp``.

        ``setmocktime`` fixes the node clock so the miner stamps the block with
        ``timestamp`` (it always dominates median-time-past + 1 here), giving us
        precise control over both the inter-block spacing and which GIP-0003
        week the parent's median time past lands in.
        """
        node = self.nodes[0]
        node.setmocktime(timestamp)
        block_hash = self.generate(node, 1, sync_fun=self.no_op)[0]
        header = node.getblockheader(block_hash)
        assert_equal(header["time"], timestamp)
        return header

    def test_energy_week_raises_nbits(self):
        node = self.nodes[0]
        self.log.info("ENERGY week: fast blocks raise nBits while ctx size is frozen")

        genesis = node.getblockheader(node.getblockhash(0))
        assert_equal(genesis["major_work_ctx_size"], CTX_SIZE_DEFAULT)
        start_difficulty = genesis["difficulty"]

        # All timestamps sit inside week 0 (energy): [EPOCH, EPOCH + 4800).
        # Mine several retarget intervals worth of blocks arriving every 60s.
        headers = []
        for i in range(1, 4 * RETARGET_INTERVAL + 1):
            headers.append(self.mine_block(DUAL_POW_EPOCH + i * FAST_SPACING))

        # The context-size (memory) dimension must not move during energy weeks.
        for header in headers:
            assert_equal(header["major_work_ctx_size"], CTX_SIZE_DEFAULT)

        # The energy difficulty must have strictly increased across the phase,
        # and nBits must have tightened (a smaller compact target = harder).
        assert_greater_than(headers[-1]["difficulty"], start_difficulty)
        assert_greater_than(int(genesis["bits"], 16), int(headers[-1]["bits"], 16))

        self.log.info(
            "  difficulty %s -> %s, bits %s -> %s, ctx size steady at %d",
            start_difficulty, headers[-1]["difficulty"],
            genesis["bits"], headers[-1]["bits"], CTX_SIZE_DEFAULT,
        )

    def test_memory_week_raises_ctx_size(self):
        node = self.nodes[0]
        self.log.info("MEMORY week: fast blocks raise ctx size while nBits is frozen")

        # Jump timestamps into week 1 (memory): [EPOCH + 4800, EPOCH + 9600).
        # Median time past lags behind the tip, so the schedule only flips to
        # MEMORY once enough week-1 blocks have entered the 11-block window;
        # mining a generous run guarantees several genuine memory retargets.
        base = DUAL_POW_EPOCH + DUAL_POW_WEEK_SECONDS
        headers = []
        for i in range(1, 5 * RETARGET_INTERVAL + 1):
            headers.append(self.mine_block(base + i * FAST_SPACING))

        # The context size must strictly increase above its default: the memory
        # dimension retargeted upward under the rising hash rate.
        final_ctx = headers[-1]["major_work_ctx_size"]
        assert_greater_than(final_ctx, CTX_SIZE_DEFAULT)

        # Locate the first block whose context size exceeded the default; from
        # that point on we are firmly in memory weeks, so the energy dimension
        # (nBits) must stay frozen while the context size keeps climbing
        # (monotonically non-decreasing).
        first_mem_idx = next(
            i for i, h in enumerate(headers)
            if h["major_work_ctx_size"] > CTX_SIZE_DEFAULT
        )
        frozen_bits = headers[first_mem_idx]["bits"]
        prev_ctx = CTX_SIZE_DEFAULT
        for header in headers[first_mem_idx:]:
            assert_equal(header["bits"], frozen_bits)
            assert_greater_than(header["major_work_ctx_size"], CTX_SIZE_DEFAULT)
            assert_greater_than(header["major_work_ctx_size"] + 1, prev_ctx)
            prev_ctx = header["major_work_ctx_size"]

        self.log.info(
            "  ctx size %d -> %d, energy bits frozen at %s across memory retargets",
            CTX_SIZE_DEFAULT, final_ctx, frozen_bits,
        )

    def run_test(self):
        self.test_energy_week_raises_nbits()
        self.test_memory_week_raises_ctx_size()


if __name__ == "__main__":
    Gip0003DualPowTest(__file__).main()
