#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Prove the functional test framework gives every node its own CTAM daemon.

BNG proof-of-work is state-sensitive: a node's CTAM daemon holds a trunk that
must track that node's own chain, block for block. Two nodes sharing one
daemon would therefore not be an efficiency detail but a correctness failure
-- each node's commits would move the other's trunk, and headers would be
accepted or rejected depending on which node last mined. Several whole
classes of functional-test failure would be explained by such a leak, so the
isolation is worth asserting directly instead of inferring it.

The test pins the isolation and producer repair at five levels:

1. config  -- each node's bitcoin.conf names a different -ctamresturl;
2. process -- each of those URLs is served by a distinct live process with its
              own state directory inside that node's datadir;
3. state   -- advancing one node's chain moves that node's trunk and no other,
              even though every daemon is running the same software on the
              same host;
4. branch -- a retained CTA-SHA256 verification branch shows up on exactly one
              daemon, and even there does not move the trunk;
5. repair  -- an unsubmitted mined winner is removed by the producer barrier
              before the next template is returned.

Level 4 also pins the rule that makes verification safe to run at all:
branch-local replay leaves trunk state untouched, and even a retained ordered
verification lineage only becomes chain prefix once BNG commits it.

Note the test does *not* assert that two daemons with different trunks digest
the same message differently. CTA-SHA256 reads only the context cells its
message visits, so a short payload really can digest identically over trunks
that differ by a block -- that was observed while writing this test, and
asserting otherwise would be a flaky check of a property CTAM does not offer.
Branch bookkeeping is the deterministic isolation probe instead.
"""

import os
import sys
from pathlib import Path

from test_framework.ctam_trunk_identity import (
    ctam_status_network_matches,
)
from test_framework.test_framework import BitcoinTestFramework, SkipTest
from test_framework.util import assert_equal, ctam_port

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "ctam"))
from ctam_server_bootstrap import (  # noqa: E402
    ctam_cta_sha256,
    ctam_status,
)

# Fixed replay input, so any digest difference between daemons can only come
# from their trunk state, never from the message.
#
# The length matters. CtaSha256 digests through BranchState::cxor(), which reads
# one trunk context cell per input bit along a sliding window (ctam
# src/state/branch.rs). A 27-bit context is 2**27 cells and one committed block
# sets only a couple of thousand of them, so a short payload visits cells that
# read zero on every daemon and digests identically over trunks that differ by a
# block -- observed with a 3-byte payload while writing this test. Cells visited
# is ceil((len+9)/64) * injection_rounds * 256, so 512 bytes visits ~37k cells;
# combined with DIVERGENCE_BLOCKS below that makes an all-zero path, and hence a
# digest collision across daemons, vanishingly unlikely rather than typical.
PROBE_PAYLOAD_BYTES = 512
PROBE_PAYLOAD_HEX = bytes((i * 37 + 11) & 0xFF for i in range(PROBE_PAYLOAD_BYTES)).hex()
PROBE_ENERGY_DIFFICULTY = 0x207FFFFF
PROBE_INJECTION_ROUNDS = 16

# Blocks node0 mines alone, to diverge its trunk from the other two. Enough that
# the probe path above crosses many set cells.
DIVERGENCE_BLOCKS = 20

# The fields of /status that describe where the trunk sits. A read-only replay
# must not change any of them.
TRUNK_FIELDS = ("trunk_hash", "bng_height", "bng_block_hash", "branch_count")


class CtamNodeIsolationTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 3
        self.setup_clean_chain = True

    def setup_network(self):
        # Start the nodes unconnected: the state-isolation check below needs
        # node0 to advance its chain without nodes 1 and 2 following it, so
        # that a trunk moving on their daemons can only mean a shared daemon.
        self.setup_nodes()

    def skip_test_if_missing_module(self):
        if os.environ.get(self.CTAM_SERVER_MODE_ENV, "auto") == "manual":
            raise SkipTest(
                f"{self.CTAM_SERVER_MODE_ENV}=manual deliberately points every node at one "
                "shared CTAM daemon, which is the arrangement this test exists to rule out"
            )

    def conf_ctam_url(self, node):
        """The -ctamresturl bitcoind actually read, from the node's bitcoin.conf."""
        for line in node.bitcoinconf.read_text(encoding="utf-8").splitlines():
            key, sep, value = line.partition("=")
            if sep and key.strip() == "ctamresturl":
                return value.strip()
        raise AssertionError(f"[node {node.index}] bitcoin.conf has no ctamresturl")

    def trunk_of(self, url):
        return {field: ctam_status(url)[field] for field in TRUNK_FIELDS}

    def probe_cta_sha256(self, url, *, keep_branch):
        return ctam_cta_sha256(
            url,
            payload_hex=PROBE_PAYLOAD_HEX,
            energy_difficulty=PROBE_ENERGY_DIFFICULTY,
            # Read back rather than hardcoded: the daemon requires the
            # request's context size to equal its live context.
            context_size=ctam_status(url)["context_size"],
            injection_rounds=PROBE_INJECTION_ROUNDS,
            keep_branch=keep_branch,
        )

    def run_test(self):
        urls = [self.conf_ctam_url(node) for node in self.nodes]

        self.log.info("Each node's bitcoin.conf names its own CTAM daemon URL")
        for node, url in zip(self.nodes, urls):
            assert_equal(url, f"http://127.0.0.1:{ctam_port(node.index)}/")
        assert_equal(len(set(urls)), self.num_nodes)

        self.log.info("Each URL is served by a distinct live process with its own state dir")
        servers_by_url = {server.url: server for server in self._ctam_servers}
        # One provisioned daemon per node and nothing else: a stale cache-node
        # daemon left running here would sit on node0's port.
        assert_equal(sorted(servers_by_url), sorted(urls))
        pids = set()
        state_dirs = set()
        for node, url in zip(self.nodes, urls):
            server = servers_by_url[url]
            assert server.process.poll() is None, f"[node {node.index}] CTAM daemon is not running"
            assert_equal(
                os.path.realpath(server.state_dir),
                os.path.realpath(os.path.join(node.datadir_path, self.CTAM_STATE_DIRNAME)),
            )
            pids.add(server.process.pid)
            state_dirs.add(os.path.realpath(server.state_dir))
        assert_equal(len(pids), self.num_nodes)
        assert_equal(len(state_dirs), self.num_nodes)

        self.log.info("Every daemon starts at the same genesis trunk state S1")
        genesis_hash = self.nodes[0].getblockhash(0)
        genesis_trunk_hashes = set()
        for url in urls:
            status = ctam_status(url)
            assert_equal(status["status"], "running")
            # This network's S0 is computed here, not taken on faith -- so this
            # also proves every CTAM server holds this network's seed blob, since
            # the blob digest and the blob-vs-zeros fill are both S0 inputs.
            assert ctam_status_network_matches(status)
            # Genesis is an ordinary block: each node connected it at startup
            # and committed it, so every daemon sits one commit off S0 rather
            # than at it. Same block over the same S0 is the same commit, so the
            # three identities must be equal -- which is the stronger baseline
            # for the divergence measured below.
            assert_equal(status["bng_height"], 0)
            assert_equal(status["bng_block_hash"], genesis_hash)
            assert status["trunk_hash"] != status["network_s0_hash"]
            genesis_trunk_hashes.add(status["trunk_hash"])
        assert_equal(len(genesis_trunk_hashes), 1)
        genesis_trunk_hash = genesis_trunk_hashes.pop()

        self.log.info("Mining on node0 alone moves only node0's trunk")
        self.generate(self.nodes[0], DIVERGENCE_BLOCKS, sync_fun=self.no_op)
        assert_equal(self.nodes[0].getblockcount(), DIVERGENCE_BLOCKS)
        assert_equal(ctam_status(urls[0])["bng_height"], DIVERGENCE_BLOCKS)
        assert_equal(ctam_status(urls[0])["bng_block_hash"], self.nodes[0].getbestblockhash())
        for i in (1, 2):
            assert_equal(self.nodes[i].getblockcount(), 0)
            # Unchanged from the genesis state asserted above -- node0's commits
            # were not visible here, so these daemons are not node0's daemon.
            assert_equal(ctam_status(urls[i])["trunk_hash"], genesis_trunk_hash)
            assert_equal(ctam_status(urls[i])["bng_height"], 0)

        self.log.info("A keep_branch=false replay reads each daemon's trunk without moving it")
        digests = []
        for url in urls:
            before = self.trunk_of(url)
            result = self.probe_cta_sha256(url, keep_branch=False)
            assert_equal(result["branch_kept"], False)
            assert_equal(len(result["digest_hex"]), 64)
            # Header replay is branch-local: only a committed branch is
            # allowed to move the trunk.
            assert_equal(self.trunk_of(url), before)
            digests.append(result["digest_hex"])
        # Nodes 1 and 2 still share the genesis trunk state, so byte-identical
        # input must give a byte-identical digest: the daemons are running the
        # same deterministic machine, and any divergence found below is state,
        # not noise.
        assert_equal(digests[1], digests[2])
        # node0's trunk carries DIVERGENCE_BLOCKS extra blocks, so the probe
        # path crosses many cells those commits set and the same input must
        # digest differently. If node0 were sharing a daemon with 1 or 2, or
        # reading their trunk, this would collide. See PROBE_PAYLOAD_BYTES for
        # why the payload has to be long for this to mean anything.
        assert digests[0] != digests[1], "node0's advanced trunk digested identically to a genesis trunk"

        self.log.info("A retained verification branch appears on one daemon only, and still does not move its trunk")
        for url in urls:
            assert_equal(ctam_status(url)["branch_count"], 0)
        trunk_before = self.trunk_of(urls[0])
        kept = self.probe_cta_sha256(urls[0], keep_branch=True)
        assert_equal(kept["branch_kept"], True)
        # Same message, same trunk, so the retained-branch replay must agree
        # with the read-only one: keeping a branch changes bookkeeping, not the
        # proof-of-work answer.
        assert_equal(kept["digest_hex"], digests[0])
        # An uncommitted branch is not the trunk: node0's chain prefix is
        # exactly where it was.
        assert_equal(ctam_status(urls[0])["trunk_hash"], trunk_before["trunk_hash"])
        assert_equal(ctam_status(urls[0])["bng_height"], trunk_before["bng_height"])
        assert_equal(ctam_status(urls[0])["bng_block_hash"], trunk_before["bng_block_hash"])
        assert_equal(ctam_status(urls[0])["branch_count"], 1)
        # ...and it is invisible to the other daemons, which is the point.
        for i in (1, 2):
            assert_equal(ctam_status(urls[i])["branch_count"], 0)

        self.log.info("Initial block sync maps each fresh daemon's zero state to BNG genesis")
        self.connect_nodes(0, 1)
        self.connect_nodes(1, 2)
        self.sync_all()
        shared_height = self.nodes[0].getblockcount()
        assert_equal(shared_height, DIVERGENCE_BLOCKS)
        for node, url in zip(self.nodes, urls):
            self.wait_until(lambda node=node, url=url: (
                ctam_status(url)["bng_height"] == node.getblockcount()
                and ctam_status(url)["bng_block_hash"] == node.getbestblockhash()
            ))

        self.log.info("The producer barrier repairs an unsubmitted mined winner before templating")
        active_tip = self.nodes[0].getbestblockhash()
        active_height = self.nodes[0].getblockcount()
        unsubmitted = self.generateblock(
            self.nodes[0],
            output="raw(55)",
            transactions=[],
            submit=False,
            sync_fun=self.no_op,
        )
        assert_equal(self.nodes[0].getbestblockhash(), active_tip)
        assert_equal(self.nodes[0].getblockcount(), active_height)
        assert_equal(ctam_status(urls[0])["bng_height"], active_height + 1)
        assert_equal(ctam_status(urls[0])["bng_block_hash"], unsubmitted["hash"])

        template = self.nodes[0].getblocktemplate({"rules": ["segwit"]})
        assert_equal(template["previousblockhash"], active_tip)
        assert_equal(ctam_status(urls[0])["bng_height"], active_height)
        assert_equal(ctam_status(urls[0])["bng_block_hash"], active_tip)

        self.log.info("A two-node competing fork atomically pivots each daemon to the winning chain")
        self.disconnect_nodes(0, 1)
        self.disconnect_nodes(1, 2)
        self.generate(self.nodes[0], 2, sync_fun=self.no_op)
        self.generate(self.nodes[1], 3, sync_fun=self.no_op)
        winning_tip = self.nodes[1].getbestblockhash()
        assert self.nodes[0].getbestblockhash() != winning_tip

        self.connect_nodes(0, 1)
        self.sync_blocks(self.nodes[:2])
        assert_equal(self.nodes[0].getbestblockhash(), winning_tip)
        for i in (0, 1):
            self.wait_until(lambda i=i: (
                ctam_status(urls[i])["bng_height"] == self.nodes[i].getblockcount()
                and ctam_status(urls[i])["bng_block_hash"] == winning_tip
            ))

        self.connect_nodes(1, 2)
        self.sync_all()
        for node, url in zip(self.nodes, urls):
            self.wait_until(lambda node=node, url=url: (
                ctam_status(url)["bng_height"] == node.getblockcount()
                and ctam_status(url)["bng_block_hash"] == node.getbestblockhash()
            ))

        self.log.info("Sequential mining across nodes: every daemon follows its own node")
        for miner in range(self.num_nodes):
            self.generate(self.nodes[miner], 1)
            for node, url in zip(self.nodes, urls):
                self.wait_until(lambda node=node, url=url: (
                    ctam_status(url)["bng_height"] == node.getblockcount()
                    and ctam_status(url)["bng_block_hash"] == node.getbestblockhash()
                ))
        assert_equal(self.nodes[0].getblockcount(), shared_height + 3 + self.num_nodes)


if __name__ == "__main__":
    CtamNodeIsolationTest(__file__).main()
