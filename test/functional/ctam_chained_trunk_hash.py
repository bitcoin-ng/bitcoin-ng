#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""The chain of trunk states a CTAM server reports, from the network identity on.

`network_s0_hash` names the network: S0, from the domain tag, the context size,
the seed blob digest and the seeding flag. It never moves. `trunk_hash` names
the position: it chains on every commit and on nothing else. The two are equal
exactly while nothing has been committed.

Cases run in order on one node's server, each on the state the last one left.

1. A started server reports `trunk_hash == network_s0_hash`.
2. The same S0, computed here from chain parameters instead of read.
3. Genesis is committed, so the trunk holds S1; undoing that commit reaches S0.
4. The same destination by the other road: a reset, from a trunk with history.
5. A 33-block chain mined one block at a time: 33 new states, one commit each.
6. Sixteen of those blocks disconnected one at a time and re-connected: the
   trunk walks back through exactly the states it recorded on the way up, and
   returns to the one it left.
7. The trunk saved, reset to S0, and rebuilt from the node's block index alone.
   The chain comes back; the identity does not, and that is the design.

Case 3 is the design requirement. Genesis is an ordinary block: it is mined,
CTA-hashed and committed like every other block, so S1 is a real trunk state and
undoing that one commit returns the trunk to S0 -- the state before anything was
mined. Every state the trunk can reach forward it can leave backward. Code that
prevents this is the thing that is wrong, whichever layer it sits in.
See spec/08-genesis-and-height-zero.md §7.

Cases 5-7 are about reproducibility, and they separate two claims that are easy
to conflate. What a rebuild owes is the chain: the same blocks at the same
heights with the same ids, each one re-proved against the state the rebuild
produced for its parent. `trunk_hash` is a narrower thing -- one link per commit
over a digest of that commit's delta -- so it comes back only when the *commit
cadence* comes back too. Case 6 reaches it by disconnecting and re-connecting;
case 7 by resetting to S0 and replaying the whole chain from the block index.
Both get the identity back, because every path that moves the trunk commits one
block at a time. A path that batched would reproduce the chain and not the
value, and reading that as a defect is the mistake this group exists to prevent.
See architecture/16-trunk-hash-and-overlays.md, doc/ctam/state-algebra.md §6 and
ctam_reindex_state_identity.py.
"""

import sys
from pathlib import Path
from urllib.error import HTTPError

from test_framework.ctam_trunk_identity import (
    BNG_RESIZE_SEED_BLOB_SHA256,
    BNG_INIT_B0_WITH_RANDOM_BLOB_SEED,
    CTAM_TRUNK_S0_TAG_V1,
    compute_ctam_s0,
    ctam_status_s0,
)
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, ctam_port

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "ctam"))
from ctam_server_bootstrap import (  # noqa: E402
    ctam_request,
    ctam_status,
    start_ctam_server,
)

#: The context size BNG runs at: CtamRestClient::MIN_MAJOR_CONTEXT_SIZE,
#: machine::DEFAULT_CONTEXT_SIZE. S0 is taken here and BNG resets here.
BNG_FLOOR_CONTEXT_SIZE = 27

#: How long a chain cases 5-7 work on. Odd on purpose: no rebuild path may
#: depend on the length being a multiple of anything, and regtest retargets
#: every 4 blocks, so 33 is not a period boundary either. Long enough that a
#: replay which folded blocks into shared commits would show up plainly in
#: rewind_depth, which case 7 asserts.
CHAIN_LENGTH = 33

#: How many blocks case 6 disconnects, one at a time, before re-connecting them.
#: The retained rewind journal holds one operand per block committed since the
#: last reset, so a span this size stays comfortably inside it.
REBUILD_SPAN = 16

#: The lowest block case 6 disconnects. The trunk therefore walks down as far as
#: REBUILD_SPAN_BASE - 1, a height whose identity case 5 recorded.
REBUILD_SPAN_BASE = CHAIN_LENGTH - REBUILD_SPAN + 1

#: Startup log lines that prove the -ctamverifychain audit in case 7 ran and
#: agreed with the chain, rather than that the node merely came back up.
#: validation.cpp:VerifyCtamChainByReplay and init.cpp's handling of its result.
REPLAY_SAVED_LOG = "CTAM full-chain replay: checkpointed the pre-replay trunk"
REPLAY_OK_LOG = ("CTAM full-chain replay verified the trunk against the active chain: "
                 f"{CHAIN_LENGTH} block(s) rebuilt and re-proved")
REPLAY_DIVERGED_LOG = "CTAM full-chain replay diverged"


def compute_network_s0_hash(context_size=BNG_FLOOR_CONTEXT_SIZE,
                            resize_seed_blob_sha256=BNG_RESIZE_SEED_BLOB_SHA256,
                            init_b0_with_random_blob_seed=BNG_INIT_B0_WITH_RANDOM_BLOB_SEED,
                            tag=CTAM_TRUNK_S0_TAG_V1):
    """S0's hash for this network, from configuration alone. Callable with no arguments.

    The arguments exist so case 2 can perturb one input at a time.
    """
    return compute_ctam_s0(resize_seed_blob_sha256=resize_seed_blob_sha256,
                           init_b0_with_random_blob_seed=init_b0_with_random_blob_seed, tag=tag,
                           floor_context_size=context_size)


#: Regtest's network identity, pinned so a changed preimage fails at import.
BNG_REGTEST_NETWORK_S0_HASH = "c5a1b4c390b9a2a4ea261c1f77e236fea035c7cb5ac5cd57323891fb84dc0ad9"
assert compute_network_s0_hash() == BNG_REGTEST_NETWORK_S0_HASH


class CtamChainedTrunkHashTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True

    def run_test(self):
        self.trunk_hash_chain = []
        self.trunk_hash_by_height = {}
        self.a_started_server_reports_its_network_identity()
        self.the_same_identity_computed_from_configuration()
        self.genesis_is_committed_and_undoing_it_reaches_s0()
        self.a_reset_reaches_s0_from_anywhere()
        self.a_mined_chain_visits_one_trunk_state_per_block()
        self.the_same_blocks_re_connected_reach_the_same_trunk_states()
        self.a_saved_trunk_is_reset_and_rebuilt_from_the_block_index()

    def trunk_at_tip(self):
        """The /status reply once the commit for node 0's current tip has landed.

        The commit runs on the validation-interface worker, so a read taken
        straight after generate() or reconsiderblock() can still show the
        previous height. Waiting on the height and then reading keeps the whole
        reply consistent with one block.
        """
        node = self.nodes[0]
        self.wait_until(
            lambda: self.ctam_status(0)["bng_height"] == node.getblockcount())
        status = self.ctam_status(0)
        assert_equal(status["bng_block_hash"], node.getbestblockhash())
        return status

    def record_trunk_hash(self, label, trunk_hash, *, expect_new=True):
        """Append one trunk state's hash to the chain.

        A commit chains the identity forward, so it can never land on a value
        the trunk already had -- not even when it restores the trunk's bits,
        which XOR being self-inverse makes possible. Undoing a commit is the one
        move that does return a previous value: the pop restores the landing
        state's recorded identity. Those callers pass expect_new=False and
        assert the exact value.
        """
        label_by_hash = {value: name for name, value in self.trunk_hash_chain}
        if expect_new:
            assert trunk_hash not in label_by_hash, (
                f"trunk state '{label}' repeats '{label_by_hash.get(trunk_hash)}': {trunk_hash}")
        self.trunk_hash_chain.append((label, trunk_hash))
        self.log.info("trunk[%d] %s = %s", len(self.trunk_hash_chain) - 1, label, trunk_hash)

    def a_started_server_reports_its_network_identity(self):
        """Case 1: one /status reply, no computation.

        Its own server, not node 0's: the claim is about a started CTAM server
        and must keep holding once genesis is committed and node 0's trunk has
        moved off S0.
        """
        self.log.info("Case 1: a started CTAM server, no node attached")
        server = start_ctam_server(port=ctam_port(self.num_nodes))
        try:
            status = ctam_status(server.url)
            assert "network_s0_hash" in status, (
                f"CTAM {status.get('ctam_version')} does not report network_s0_hash")

            assert_equal(status["trunk_hash"], status["network_s0_hash"])
            assert_equal(status["bng_height"], None)
            assert_equal(status["bng_block_hash"], None)

            assert_equal(status["context_size"], BNG_FLOOR_CONTEXT_SIZE)
        finally:
            server.stop()

    def the_same_identity_computed_from_configuration(self):
        """Case 2: regtest's S0 from chain parameters, against what node 0's server reports.

        Case 1 compared two fields of one reply, so it passes on a server
        configured for any network. This side reads nothing from the server.
        """
        self.log.info("Case 2: S0 from regtest chain parameters")
        expected_s0_hash = compute_network_s0_hash()
        status = self.ctam_status(0)

        # Checked first so a failure names the config field to edit. The
        # identity comparison below does not depend on them.
        assert_equal(status["resize_seed_blob_sha256"], BNG_RESIZE_SEED_BLOB_SHA256)
        assert_equal(status["init_b0_with_random_blob_seed"], BNG_INIT_B0_WITH_RANDOM_BLOB_SEED)
        assert_equal(status["min_context_size"], BNG_FLOOR_CONTEXT_SIZE)

        assert_equal(status["network_s0_hash"], expected_s0_hash)

        self.log.info("Each of the four inputs is load-bearing")
        for label, wrong_s0_hash in (
            ("floor context size",
             compute_network_s0_hash(context_size=BNG_FLOOR_CONTEXT_SIZE + 1)),
            ("seed blob digest",
             compute_network_s0_hash(resize_seed_blob_sha256="00" * 32)),
            ("blob-vs-zeros fill",
             compute_network_s0_hash(init_b0_with_random_blob_seed=not BNG_INIT_B0_WITH_RANDOM_BLOB_SEED)),
            ("domain tag",
             compute_network_s0_hash(tag=b"BNG/CTAM/TrunkS0/2")),
        ):
            assert wrong_s0_hash != expected_s0_hash, f"changing the {label} did not change S0"
            assert wrong_s0_hash != status["network_s0_hash"], (
                f"the server matches an S0 computed with the wrong {label}")

        assert_equal(self.nodes[0].getblockcount(), 0)

        # This server's trunk is already off S0: genesis is an ordinary block
        # and was committed when the node connected it, so trunk_hash holds S1
        # and case 3 names it. S0 is where the chain of states starts, and it is
        # the value case 3 returns the trunk to.
        self.record_trunk_hash("S0", status["network_s0_hash"])

    def genesis_is_committed_and_undoing_it_reaches_s0(self):
        """Case 3: the trunk holds S1 = (0, genesis id), and popping it lands on S0.

        Ordered so the first assertion to fail names what is missing.
        """
        self.log.info("Case 3: genesis's commit and its undo")
        node = self.nodes[0]
        genesis_block_hash = node.getblockhash(0)
        url = self.ctam_url(0)
        status = self.ctam_status(0)

        assert status["bng_height"] is not None, (
            "the trunk carries no checkpoint after genesis was connected. Genesis is an "
            "ordinary block and is committed like every other block -- spec/08 §7")

        assert_equal(status["bng_height"], 0)
        assert_equal(status["bng_block_hash"], genesis_block_hash)
        assert status["trunk_hash"] != BNG_REGTEST_NETWORK_S0_HASH, (
            "the trunk still reports the network identity as its position, so genesis's "
            "commit did not chain the identity")
        assert not ctam_status_s0(status)
        self.record_trunk_hash("S1 (genesis)", status["trunk_hash"])

        assert status["rewind_usable_depth"] >= 1, (
            f"genesis's commit is retained but not rewindable (rewind_depth="
            f"{status['rewind_depth']}, rewind_usable_depth={status['rewind_usable_depth']}). "
            "Its landing state is S0, which a reset reproduces byte-identically at the same "
            "context size -- so it needs no parent checkpoint and no journal reconstruction, "
            "and the commit must count as usable runway")

        # Create an empty branch, rewind it, commit it untouched as a pure pop.
        # No back_to target: S0 has no height, so the undo is named by how many
        # commits to pop, not by where to land. S0 is the one landing state that
        # needs no history to reach -- a reset reproduces it from configuration.
        branch_key = ctam_request(url, "branches", method="POST")["new_branch_key"]
        try:
            try:
                ctam_request(url, f"branches/{branch_key}/rewind", {
                    "tip_height": 0,
                    "tip_block_hash": genesis_block_hash,
                    "tip_context_size": status["context_size"],
                    "back_to_context_size": BNG_FLOOR_CONTEXT_SIZE,
                    "num_of_commits": 1,
                })
            except HTTPError as exc:
                raise AssertionError(
                    f"CTAM rejected a pure pop of genesis's commit with HTTP {exc.code}: "
                    f"{exc.read().decode('utf-8', 'replace')}. A commit that can be made can "
                    "be undone; requiring a back_to height for the undo makes S0 unreachable, "
                    "because S0 has no height") from exc

            # No body: that is what makes an untouched rewind branch a pure pop.
            ctam_request(url, f"branches/{branch_key}/commit", method="POST")
        finally:
            try:
                ctam_request(url, f"branches/{branch_key}", method="DELETE")
            except HTTPError:
                pass  # already gone once committed

        rewound = self.ctam_status(0)
        assert_equal(rewound["trunk_hash"], BNG_REGTEST_NETWORK_S0_HASH)
        assert_equal(rewound["bng_height"], None)
        assert_equal(rewound["bng_block_hash"], None)
        assert ctam_status_s0(rewound)
        assert_equal(rewound["network_s0_hash"], BNG_REGTEST_NETWORK_S0_HASH)
        self.record_trunk_hash("S0, by undoing genesis", rewound["trunk_hash"], expect_new=False)

    def a_reset_reaches_s0_from_anywhere(self):
        """Case 4: the same destination by the other road.

        A rewind walks history backwards and needs it to be there. A reset does
        not: it reseeds the trunk from configuration, so it reaches S0 from any
        state and costs nothing to say. That is why case 3's landing state needs
        no parent checkpoint -- the server can already produce it on demand.

        Runs last. It clears the trunk under a node whose chain has blocks in
        it, so nothing may depend on the trunk afterwards.
        """
        self.log.info("Case 4: reset from a trunk with history")
        node = self.nodes[0]
        url = self.ctam_url(0)

        # Reset is only interesting from somewhere else, and case 3 left the
        # trunk at S0. Mine so the trunk carries a checkpoint again.
        self.generate(node, 1)
        self.wait_until(lambda: self.ctam_status(0)["bng_height"] == node.getblockcount())
        moved = self.ctam_status(0)
        assert not ctam_status_s0(moved)
        self.record_trunk_hash("mined, before reset", moved["trunk_hash"])

        reset = ctam_request(url, "admin/reset", {
            "context_size": BNG_FLOOR_CONTEXT_SIZE,
            "bng_height": None,
            "bng_block_hash": None,
        })
        assert_equal(reset["status"], "reset")
        assert_equal(reset["trunk_hash"], BNG_REGTEST_NETWORK_S0_HASH)

        after = self.ctam_status(0)
        assert_equal(after["trunk_hash"], BNG_REGTEST_NETWORK_S0_HASH)
        assert_equal(after["bng_height"], None)
        assert_equal(after["bng_block_hash"], None)
        assert ctam_status_s0(after)

        # Nothing moves the network identity, a reset least of all.
        assert_equal(after["network_s0_hash"], BNG_REGTEST_NETWORK_S0_HASH)
        self.record_trunk_hash("S0, by reset", after["trunk_hash"], expect_new=False)

    def a_mined_chain_visits_one_trunk_state_per_block(self):
        """Case 5: mine to CHAIN_LENGTH one block at a time, recording every state.

        This is the baseline cases 6 and 7 compare against, and what makes it a
        baseline is the cadence: one block, one commit, one new identity. The
        count of retained rewind operands is the count of checkpointed commits,
        so a step of exactly 1 per block states that cadence in a value the
        server reports rather than one this test assumes.

        Case 4 left the trunk at S0 under a node that already has a block, so
        the first block mined here goes through the producer barrier's realign
        and is committed at the realign's cadence, not this loop's. Recording
        starts after it.
        """
        self.log.info("Case 5: a %d-block chain, one commit per block", CHAIN_LENGTH)
        node = self.nodes[0]

        self.generate(node, 1)
        self.trunk_at_tip()

        depth = self.ctam_status(0)["rewind_depth"]
        for _ in range(CHAIN_LENGTH - node.getblockcount()):
            self.generate(node, 1)
            status = self.trunk_at_tip()
            height = status["bng_height"]

            assert_equal(status["rewind_depth"], depth + 1)
            depth = status["rewind_depth"]

            self.trunk_hash_by_height[height] = status["trunk_hash"]
            self.record_trunk_hash(f"height {height}", status["trunk_hash"])

        assert_equal(node.getblockcount(), CHAIN_LENGTH)
        assert_equal(self.trunk_hash_by_height[CHAIN_LENGTH], self.ctam_status(0)["trunk_hash"])
        # record_trunk_hash() already rejects a repeat against everything this file
        # has seen; this says the same thing about the map the next two cases
        # index into, so a comparison there cannot pass against the wrong height.
        assert_equal(len(set(self.trunk_hash_by_height.values())), len(self.trunk_hash_by_height))

    def the_same_blocks_re_connected_reach_the_same_trunk_states(self):
        """Case 6: disconnect REBUILD_SPAN blocks one at a time, then re-connect them.

        Each disconnect is a pure pop of one commit, so the trunk lands on the
        state it held at that height and reports the identity recorded there.
        The re-connect commits once per block, the cadence the blocks were mined
        at, so the walk up ends on exactly the identity the walk down started
        from. Same base state, same blocks, same cadence: that is the whole of
        what reproducibility can mean for an identity that chains per commit,
        and an equal value at the end is only reachable by applying an equal
        sequence of commits.

        The per-height check is on the way down. Coming back up is one
        activation -- reconsiderblock clears the failure flag on the block, its
        ancestors and its descendants -- so the states in between are the ones
        the walk down just checked, in the other direction.
        """
        self.log.info("Case 6: %d blocks disconnected one at a time and re-connected",
                      REBUILD_SPAN)
        node = self.nodes[0]
        tip_block_hash = node.getbestblockhash()

        # Read the ids before invalidating anything: past the first disconnect
        # these heights are off the end of the active chain and getblockhash()
        # refuses them.
        block_hash_by_height = {h: node.getblockhash(h)
                                for h in range(REBUILD_SPAN_BASE, CHAIN_LENGTH + 1)}

        for height in range(CHAIN_LENGTH, REBUILD_SPAN_BASE - 1, -1):
            node.invalidateblock(block_hash_by_height[height])
            assert_equal(node.getblockcount(), height - 1)
            status = self.trunk_at_tip()
            assert_equal(status["trunk_hash"], self.trunk_hash_by_height[height - 1])
        self.record_trunk_hash(
            f"height {REBUILD_SPAN_BASE - 1}, by disconnecting {REBUILD_SPAN} blocks",
            self.ctam_status(0)["trunk_hash"], expect_new=False)

        node.reconsiderblock(block_hash_by_height[REBUILD_SPAN_BASE])
        self.wait_until(lambda: node.getblockcount() == CHAIN_LENGTH)
        assert_equal(node.getbestblockhash(), tip_block_hash)

        rebuilt = self.trunk_at_tip()
        assert_equal(rebuilt["trunk_hash"], self.trunk_hash_by_height[CHAIN_LENGTH])
        assert_equal(rebuilt["context_size"], BNG_FLOOR_CONTEXT_SIZE)
        self.record_trunk_hash(f"height {CHAIN_LENGTH}, re-connected",
                               rebuilt["trunk_hash"], expect_new=False)

    def a_saved_trunk_is_reset_and_rebuilt_from_the_block_index(self):
        """Case 7: save the trunk, reset it to S0, rebuild the chain from the index.

        The rebuild's only input is the node's block index. The reset is what
        makes that true, and the saved checkpoint is deliberately left unread:
        it is there to be compared against, not restored from.

        Two things come back, and both are asserted.

        - The chain does. Every id at every height is re-derived through CTAM
          from S0 and comes back identical, and the audit re-proves each block
          against the state the rebuild produced for its parent -- a single bit
          the rebuild reproduced differently would flip a digest and miss its
          target. That is the reproducibility claim consensus rests on.
        - The identity does too, and only because the cadence matches. The
          replay commits one block at a time, as mining did, so it folds the
          same number of links over the same per-block deltas. A replay that
          batched would reproduce the chain and not the identity; that is not a
          defect in the identity, it is what a history commitment is for. See
          architecture/16-trunk-hash-and-overlays.md.

        Runs last: it takes the node down, restarts it under -ctamverifychain,
        and leaves the chain one block longer than the cases above assume.
        """
        self.log.info("Case 7: the trunk saved, reset to S0, and rebuilt from the block index")
        node = self.nodes[0]
        url = self.ctam_url(0)
        tip_block_hash = node.getbestblockhash()
        block_hashes = [node.getblockhash(h) for h in range(CHAIN_LENGTH + 1)]
        mined_trunk_hash = self.trunk_hash_by_height[CHAIN_LENGTH]

        # The node repairs a trunk that moved out from under it as soon as it
        # needs one, so it goes down before the reset rather than after, and the
        # reset stays observable.
        self.stop_node(0)

        saved = ctam_request(url, "admin/state/save", {"fsync": True})
        assert_equal(saved["status"], "saved")
        assert_equal(saved["checkpoint_height"], CHAIN_LENGTH)
        assert_equal(saved["checkpoint_block_hash"], tip_block_hash)
        assert_equal(saved["trunk_hash"], mined_trunk_hash)

        reset = ctam_request(url, "admin/reset", {
            "context_size": BNG_FLOOR_CONTEXT_SIZE,
            "bng_height": None,
            "bng_block_hash": None,
        })
        assert_equal(reset["status"], "reset")
        assert_equal(reset["trunk_hash"], BNG_REGTEST_NETWORK_S0_HASH)
        assert reset["trunk_hash"] != mined_trunk_hash, (
            f"a reset of a {CHAIN_LENGTH}-block trunk left the identity where it was")

        cleared = self.ctam_status(0)
        assert ctam_status_s0(cleared)
        assert_equal(cleared["bng_height"], None)
        assert_equal(cleared["bng_block_hash"], None)
        self.record_trunk_hash("S0, before the rebuild", cleared["trunk_hash"], expect_new=False)

        # The reset is in memory only, so the checkpoint on disk still names the
        # trunk that was there. The rebuild below does not read it: alignment
        # decides off the live /status, and its own reset overwrites this.
        assert_equal(cleared["state_in_sync"], False)
        on_disk = ctam_request(url, "admin/state")
        assert_equal(on_disk["checkpoint_height"], CHAIN_LENGTH)
        assert_equal(on_disk["checkpoint_block_hash"], tip_block_hash)
        assert_equal(on_disk["trunk_hash"], mined_trunk_hash)

        with node.assert_debug_log(expected_msgs=[REPLAY_SAVED_LOG, REPLAY_OK_LOG],
                                   unexpected_msgs=[REPLAY_DIVERGED_LOG],
                                   timeout=240):
            self.start_node(0, extra_args=["-ctamverifychain"])

        self.log.info("The chain is reproduced: same tip, same id at every height")
        assert_equal(node.getblockcount(), CHAIN_LENGTH)
        assert_equal(node.getbestblockhash(), tip_block_hash)
        assert_equal([node.getblockhash(h) for h in range(CHAIN_LENGTH + 1)], block_hashes)

        rebuilt = self.trunk_at_tip()
        assert_equal(rebuilt["context_size"], BNG_FLOOR_CONTEXT_SIZE)
        assert_equal(rebuilt["state_in_sync"], True)
        assert not ctam_status_s0(rebuilt)

        # The cadence the identity equality rests on, measured rather than
        # assumed: the reset cleared the journal, so every retained operand
        # below was pushed by this rebuild -- one per block, genesis included.
        assert_equal(rebuilt["rewind_depth"], CHAIN_LENGTH + 1)

        self.log.info("The trunk identity is reproduced: same chain, same cadence, same value")
        assert_equal(rebuilt["trunk_hash"], mined_trunk_hash)
        # Not a new state, the same one reached a second way -- so this asserts
        # the value rather than appending a fresh link.
        self.record_trunk_hash(f"height {CHAIN_LENGTH}, rebuilt from the block index",
                               rebuilt["trunk_hash"], expect_new=False)

        # The rebuilt trunk is not merely self-consistent: it is the state the
        # next block has to be mined against.
        self.generate(node, 1)
        extended = self.trunk_at_tip()
        assert_equal(extended["bng_height"], CHAIN_LENGTH + 1)
        self.record_trunk_hash(f"height {CHAIN_LENGTH + 1}, mined on the rebuilt trunk",
                               extended["trunk_hash"])


if __name__ == "__main__":
    CtamChainedTrunkHashTest(__file__).main()
