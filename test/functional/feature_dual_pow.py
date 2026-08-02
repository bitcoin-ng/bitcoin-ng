#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""GIP-0003 dual proof-of-work retargeting through a live CTAM daemon.

GIP-0003 splits difficulty into two dimensions that are retargeted on
*alternating* weeks, selected by the parent block's median time past:

  * ENERGY weeks retarget the header ``nBits`` (energy difficulty).
  * MEMORY weeks retarget ``nMajorWorkCtxSize`` (the CTAM major-work context
    size exponent).

Only one dimension moves per retarget interval; the other is frozen. The node
runs with ``-test=powretargeting`` (the only test that does — everything else
runs frozen-difficulty regtest) and mines through the CTAM REST daemon, so a
memory retarget exercises the full resize orchestration: consensus demands a
larger ``nMajorWorkCtxSize``, the production barrier resizes the daemon via
``POST /admin/context-size`` before mining, and the daemon's live context
follows the chain. Header verification itself remains branch-local and never
resizes or commits the trunk.

Six phases, choreographed with ``setmocktime`` (no wall-clock waiting):

  A. Energy week, rising hashrate: blocks 150s apart inside week 0. Every
     4-block boundary tightens ``nBits``; ``major_work_ctx_size`` stays 27.
  B. Cross into the memory week: jump stamps past ``epoch + 4800`` and mine
     filler blocks until the parent's median-time-past crosses the boundary.
     No difficulty assertions — the min-difficulty rule may fire on the jump.
  C. Memory week, rising hashrate: fast cadence again. Boundaries now raise
     ``major_work_ctx_size`` (27 -> 28 -> 29 for pure 150s intervals) while
     ``nBits`` stays frozen at its value entering the week. The daemon's
     ``context_size`` must track the chain tip — the end-to-end proof of the
     resize orchestration.
  D. Reject a template-derived header with a non-consensus context size, and
     separately reject one below the absolute context-size floor.
  E. Force a forward 29 -> 28 shrink and 28 -> 29 regrow, proving ordered
     transitions, prepared-transition consumption, and soft backing release.
  F. Invalidate/reconsider across a resize twice, then rewind beyond CTAM's
     retained runway and require reset plus ordered replay to reconverge.
  G. Settle OP8 (replay determinism) on the chain A-F built: restart with
     ``-ctamverifychain``, which saves the trunk, resets it to the zero state,
     and rebuilds it by replaying every header while re-proving each one against
     the state the rebuild produced for its parent. That chain carries the
     retargets *and* the 27 -> 28 -> 29 -> 28 -> 29 transitions in chain order,
     which is exactly what OP8 asks to be shown deterministic; a single bit that
     a resize reproduced differently would flip a digest and fail its target.
"""

from __future__ import annotations

from ctam_mining_flows import CtamMiningFlowsTest
from test_framework.blocktools import create_block
from test_framework.util import (
    assert_equal,
    assert_greater_than,
    assert_greater_than_or_equal,
)

# Consensus constants mirrored from the regtest chainparams (see
# src/kernel/chainparams.cpp) and src/primitives/block.h. Keep these in sync if
# the regtest GIP-0003 schedule ever changes.
DUAL_POW_EPOCH = 1598880000            # regtest genesis time; week 0 (energy)
DUAL_POW_WEEK_SECONDS = 8 * 10 * 60    # 4800s: two retarget periods per week
RETARGET_INTERVAL = 4                  # nPowTargetTimespan / nPowTargetSpacing
TARGET_SPACING = 10 * 60               # 600s
CTX_SIZE_DEFAULT = 27                  # BNG_MAJOR_WORK_CTX_SIZE_DEFAULT

# Phase A/C cadence: fast enough that every boundary clamps at timespan/4
# (maximum upward pressure), yet under 2*TARGET_SPACING so the testnet
# min-difficulty exception never fires inside a phase.
FAST_SPACING = 150
# Phase B filler cadence: crosses the remaining week-0 time in few blocks while
# keeping the total mock-time budget inside week 1.
FILLER_SPACING = 300


class Gip0003DualPowTest(CtamMiningFlowsTest):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1
        self.extra_args = [self.ctam_node_args() + ["-test=powretargeting"]]
        self.uses_wallet = None
        self.supports_cli = False

    def mine_block(self, timestamp):
        """Mine one CTAM-solved block whose header time is exactly ``timestamp``."""
        node = self.nodes[0]
        node.setmocktime(timestamp)
        block_hash = self.mine_blocks(node, 1)[0]
        header = node.getblockheader(block_hash)
        assert_equal(header["time"], timestamp)
        return header

    def phase_a_energy_week_raises_nbits(self):
        node = self.nodes[0]
        self.log.info("Phase A - ENERGY week: fast blocks raise nBits, ctx size frozen at %d", CTX_SIZE_DEFAULT)

        genesis = node.getblockheader(node.getblockhash(0))
        assert_equal(genesis["major_work_ctx_size"], CTX_SIZE_DEFAULT)

        # Two full retarget intervals inside week 0: boundaries at heights 4, 8.
        headers = []
        for i in range(1, 2 * RETARGET_INTERVAL + 1):
            headers.append(self.mine_block(DUAL_POW_EPOCH + i * FAST_SPACING))

        for header in headers:
            assert_equal(header["major_work_ctx_size"], CTX_SIZE_DEFAULT)

        # Difficulty strictly increases across each boundary and is constant in
        # between (150s spacing never triggers the min-difficulty exception).
        prev = genesis
        for header in headers:
            if header["height"] % RETARGET_INTERVAL == 0:
                assert_greater_than(header["difficulty"], prev["difficulty"])
                assert_greater_than(int(prev["bits"], 16), int(header["bits"], 16))
            else:
                assert_equal(header["bits"], prev["bits"])
            prev = header
        assert_greater_than(headers[-1]["difficulty"], genesis["difficulty"])

        self.log.info(
            "  difficulty %s -> %s, bits %s -> %s",
            genesis["difficulty"], headers[-1]["difficulty"],
            genesis["bits"], headers[-1]["bits"],
        )

    def phase_b_cross_into_memory_week(self):
        node = self.nodes[0]
        self.log.info("Phase B - cross the week boundary until the parent MTP is in the memory week")

        week_boundary = DUAL_POW_EPOCH + DUAL_POW_WEEK_SECONDS
        timestamp = week_boundary + FAST_SPACING
        fillers = 0
        while node.getblockheader(node.getbestblockhash())["mediantime"] <= week_boundary:
            header = self.mine_block(timestamp)
            assert_equal(header["major_work_ctx_size"], CTX_SIZE_DEFAULT)
            timestamp += FILLER_SPACING
            fillers += 1
            assert fillers <= 15, "parent MTP failed to cross the week boundary"

        self.log.info("  %d filler blocks; tip MTP is now in week 1 (memory)", fillers)
        return timestamp

    def phase_c_memory_week_raises_ctx_size(self, ctam, timestamp):
        node = self.nodes[0]
        self.log.info("Phase C - MEMORY week: fast blocks raise ctx size, nBits frozen")

        tip = node.getblockheader(node.getbestblockhash())
        frozen_bits = tip["bits"]
        assert_equal(tip["major_work_ctx_size"], CTX_SIZE_DEFAULT)

        # Two full retarget intervals: heights guarantee exactly two boundaries,
        # each raising the ctx exponent by exactly +1 (clamped span).
        headers = []
        for i in range(2 * RETARGET_INTERVAL):
            headers.append(self.mine_block(timestamp + i * FAST_SPACING))

        prev_ctx = CTX_SIZE_DEFAULT
        for header in headers:
            assert_equal(header["bits"], frozen_bits)
            assert_greater_than_or_equal(header["major_work_ctx_size"], prev_ctx)
            prev_ctx = header["major_work_ctx_size"]

        final_ctx = headers[-1]["major_work_ctx_size"]
        assert_equal(final_ctx, 29)

        # The daemon followed the chain through the memory retargets: the
        # resize orchestration kept its live context equal to the tip's.
        status = ctam.status()
        assert_equal(status["context_size"], final_ctx)
        assert_equal(status["bng_height"], node.getblockcount())
        assert_equal(status["bng_block_hash"], node.getbestblockhash())

        self.log.info(
            "  ctx size %d -> %d with bits frozen at %s; daemon context followed",
            CTX_SIZE_DEFAULT, final_ctx, frozen_bits,
        )
        return headers

    def phase_d_reject_invalid_ctx_size(self):
        node = self.nodes[0]
        template = node.getblocktemplate({"rules": ["segwit"]})
        expected_ctx = template["major_work_ctx_size"]
        expected_height = template["height"]

        self.log.info("Phase D - reject non-consensus and below-floor CTAM context sizes")
        wrong_ctx = create_block(tmpl=template)
        wrong_ctx.nMajorWorkCtxSize = expected_ctx + 1
        assert_equal(node.submitblock(wrong_ctx.serialize().hex()), "bad-ctam-major")

        below_floor = create_block(tmpl=template)
        below_floor.nMajorWorkCtxSize = CTX_SIZE_DEFAULT - 1
        assert_equal(node.submitblock(below_floor.serialize().hex()), "bad-major-work-ctx-size")

        # The header's own height claim is checked against the connected
        # parent's, never used instead of it: every value but the right one is
        # bad-height, whether it is off by one, the parent's own height, zero,
        # or the top of the uint32_t range a peer could put there.
        self.log.info("Phase D - reject header heights that disagree with the parent")
        for claimed in (expected_height + 1, expected_height - 1, 0, 0xFFFFFFFF):
            wrong_height = create_block(tmpl=template)
            wrong_height.nHeight = claimed
            assert_equal(node.submitblock(wrong_height.serialize().hex()), "bad-height")

        # The rejections above are about the claim and nothing else: the same
        # template without the override carries the right height. It is not
        # submitted as a positive control, because on regtest's easy energy
        # target an unsolved header meets the CTAM digest target about half the
        # time, so submitting it would sometimes mine a block and move the tip
        # the later phases measure from.
        assert_equal(create_block(tmpl=template).nHeight, expected_height)

    def phase_e_shrink_then_regrow(self, ctam):
        node = self.nodes[0]
        self.log.info("Phase E - shrink then regrow applies context transitions in chain order")

        tip = node.getblockheader(node.getbestblockhash())
        assert_equal(tip["height"] + 2, 6 * RETARGET_INTERVAL)
        assert_equal(tip["major_work_ctx_size"], 29)

        # Height 24 retargets from blocks 20..23. Place block 23 exactly at
        # twice the target timespan from block 20 so block 24 shrinks by one.
        period_first = node.getblockheader(node.getblockhash(5 * RETARGET_INTERVAL))
        shrink_parent_time = period_first["time"] + 2 * RETARGET_INTERVAL * TARGET_SPACING
        self.mine_block(shrink_parent_time)
        boundary_time = shrink_parent_time + FAST_SPACING

        # Prepare, but do not mine, the shrink block. The resize is persisted
        # against the height-23 parent and must survive a bitcoind restart
        # without being duplicated, discarded, or attached to another block.
        node.setmocktime(boundary_time)
        template = node.getblocktemplate({"rules": ["segwit"]})
        assert_equal(template["height"], 6 * RETARGET_INTERVAL)
        assert_equal(template["major_work_ctx_size"], 28)
        prepared_parent = node.getbestblockhash()
        status = ctam.status()
        assert_equal(status["context_size"], 28)
        assert_equal(status["pending_context_resizes"], 1)
        assert_equal(status["bng_block_hash"], prepared_parent)
        assert_equal(status["state_in_sync"], True)

        self.restart_node(0, extra_args=self.extra_args[0])
        node = self.nodes[0]
        status = ctam.status()
        assert_equal(status["context_size"], 28)
        assert_equal(status["pending_context_resizes"], 1)
        assert_equal(status["bng_block_hash"], prepared_parent)

        shrink = self.mine_block(boundary_time)
        assert_equal(shrink["height"], 6 * RETARGET_INTERVAL)
        assert_equal(shrink["major_work_ctx_size"], 28)

        status = ctam.status()
        assert_equal(status["context_size"], 28)
        assert_greater_than_or_equal(status["backing_context_size"], 29)
        assert_equal(status["pending_context_resizes"], 0)
        assert_equal(status["bng_block_hash"], shrink["hash"])

        # Four fast blocks put the next boundary at height 28. Its observed
        # period is inside the <= target/2 threshold, so memory regrows to 29.
        regrow_headers = []
        for i in range(1, RETARGET_INTERVAL + 1):
            regrow_headers.append(self.mine_block(shrink["time"] + i * FAST_SPACING))
        regrow = regrow_headers[-1]
        assert_equal(regrow["height"], 7 * RETARGET_INTERVAL)
        assert_equal(regrow["major_work_ctx_size"], 29)

        status = ctam.status()
        assert_equal(status["context_size"], 29)
        assert_equal(status["pending_context_resizes"], 0)
        assert_equal(status["bng_block_hash"], regrow["hash"])
        self.log.info("  context shrank 29 -> 28 and regrew 28 -> 29 with every transition checkpointed")

    def phase_f_reorg_across_resize_and_history_runway(self, ctam, memory_headers):
        node = self.nodes[0]
        full_tip = node.getbestblockhash()
        full_height = node.getblockcount()
        full_ctx = node.getblockheader(full_tip)["major_work_ctx_size"]

        transition = next(
            header for header in memory_headers
            if header["major_work_ctx_size"] > CTX_SIZE_DEFAULT
        )
        rewind_tip = transition["previousblockhash"]
        rewind_header = node.getblockheader(rewind_tip)

        self.log.info("Phase F - invalidate/reconsider across a CTAM resize boundary")
        for attempt in range(2):
            node.invalidateblock(transition["hash"])
            assert_equal(node.getbestblockhash(), rewind_tip)
            self.wait_until(
                lambda: (
                    ctam.status().get("bng_block_hash") == rewind_tip
                    and ctam.status().get("context_size") == rewind_header["major_work_ctx_size"]
                )
            )

            node.reconsiderblock(transition["hash"])
            self.wait_until(lambda: node.getbestblockhash() == full_tip)
            self.wait_until(
                lambda: (
                    ctam.status().get("bng_block_hash") == full_tip
                    and ctam.status().get("context_size") == full_ctx
                )
            )
            self.log.info("  resize-boundary flap %d converged in both directions", attempt + 1)

        # Exceed CTAM's default 16-operand rewind runway. The controller must
        # choose reset + ordered replay instead of issuing a doomed series of
        # one-block rewinds, then reconstruct the full chain on reconsider.
        deep_block = node.getblockhash(2)
        height_one = node.getblockhash(1)
        node.invalidateblock(deep_block)
        assert_equal(node.getbestblockhash(), height_one)
        self.wait_until(
            lambda: (
                ctam.status().get("bng_height") == 1
                and ctam.status().get("bng_block_hash") == height_one
                and ctam.status().get("context_size") == CTX_SIZE_DEFAULT
            )
        )

        node.reconsiderblock(deep_block)
        self.wait_until(lambda: node.getblockcount() == full_height)
        assert_equal(node.getbestblockhash(), full_tip)
        self.wait_until(
            lambda: (
                ctam.status().get("bng_height") == full_height
                and ctam.status().get("bng_block_hash") == full_tip
                and ctam.status().get("context_size") == full_ctx
            )
        )
        self.log.info("  deep rewind beyond the retained runway reset/replayed and reconverged")

    def phase_g_full_chain_replay_audit(self, ctam):
        node = self.nodes[0]
        self.log.info("Phase G - -ctamverifychain rebuilds the trunk from zero and re-proves every block")

        tip = node.getbestblockhash()
        height = node.getblockcount()
        tip_ctx = node.getblockheader(tip)["major_work_ctx_size"]
        generation_before = ctam.request("GET", "admin/state")["generation"]

        with node.assert_debug_log(
            expected_msgs=[
                "CTAM full-chain replay: checkpointed the pre-replay trunk",
                f"CTAM full-chain replay verified the trunk against the active chain: {height} block(s) rebuilt and re-proved",
            ],
            unexpected_msgs=["CTAM full-chain replay diverged"],
            timeout=10,
        ):
            self.restart_node(0, extra_args=self.extra_args[0] + ["-ctamverifychain"])
        node = self.nodes[0]

        # The audit really did destroy and rebuild: save, durable reset, and a
        # checkpoint per committed segment all bump the persisted generation.
        assert_greater_than(ctam.request("GET", "admin/state")["generation"], generation_before + 2)

        status = ctam.status()
        assert_equal(status["bng_height"], height)
        assert_equal(status["bng_block_hash"], tip)
        assert_equal(status["context_size"], tip_ctx)
        assert_equal(status["state_in_sync"], True)

        # The rebuilt state is not merely self-consistent: it is the state the
        # next block has to be mined against.
        self.mine_block(node.getblockheader(tip)["time"] + FAST_SPACING)
        assert_equal(node.getblockcount(), height + 1)
        self.log.info("  %d block(s) replayed from the zero state, all re-proved, mining resumed", height)

    def run_test(self):
        with self.running_ctam_server() as ctam:
            self.reset_ctam_state(ctam)
            self.assert_ctam_empty(ctam)
            self.start_mining_node(0)

            self.phase_a_energy_week_raises_nbits()
            timestamp = self.phase_b_cross_into_memory_week()
            memory_headers = self.phase_c_memory_week_raises_ctx_size(ctam, timestamp)
            self.phase_d_reject_invalid_ctx_size()
            self.phase_e_shrink_then_regrow(ctam)
            self.phase_f_reorg_across_resize_and_history_runway(ctam, memory_headers)
            self.phase_g_full_chain_replay_audit(ctam)

            self.stop_node(0)
            # Leave the (possibly shared) daemon at the default context so
            # subsequent suites start from a clean ctx-27 state.
            self.reset_ctam_state(ctam)


if __name__ == "__main__":
    Gip0003DualPowTest(__file__).main()
