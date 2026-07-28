#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""CTA-SHA256 block solving for Python-built functional-test blocks."""

from __future__ import annotations

import json
import time
from urllib.error import HTTPError
from urllib.parse import urljoin
from urllib.request import Request, urlopen

from test_framework.authproxy import JSONRPCException


NONCE_OFFSET = 111
MAX_NONCE = 0xFFFFFFFF


class CtamBlockSolver:
    """Mine Python CBlock headers on retained CTAM branches.

    A solved block is speculative until the node accepts it, so its winning
    CTAM branch is retained rather than committed. A child clones that branch;
    a block extending the daemon's committed trunk starts from the trunk.
    """

    def __init__(self):
        self._nodes = []
        self._urls = {}
        self._branches = {}
        self._node_tips = {}
        self._trunk_states = {}

    def configure(self, nodes, urls):
        self._nodes = list(nodes)
        self._urls = dict(urls)
        self._branches.clear()
        self._node_tips.clear()
        self._trunk_states.clear()

    @staticmethod
    def _request(url, method, path, payload=None, *, timeout=30):
        data = None
        headers = {}
        if payload is not None:
            data = json.dumps(payload).encode("utf-8")
            headers["content-type"] = "application/json"
        elif method == "POST":
            data = b"{}"
            headers["content-type"] = "application/json"
        request = Request(
            urljoin(url if url.endswith("/") else f"{url}/", path),
            data=data,
            headers=headers,
            method=method,
        )
        with urlopen(request, timeout=timeout) as response:
            return json.loads(response.read().decode("utf-8"))

    def _live_nodes(self):
        return [node for node in self._nodes if node.running and node.index in self._urls]

    def _drain_tip_commits(self):
        for node in self._live_nodes():
            node.syncwithvalidationinterfacequeue()

            url = self._urls[node.index]
            tip = node.getbestblockhash()
            previous_tip = self._node_tips.get(url)
            if previous_tip is not None and previous_tip != tip:
                self._forget_url_branches(url)
            self._node_tips[url] = tip

    def _forget_url_branches(self, url):
        self._branches = {
            location: branch
            for location, branch in self._branches.items()
            if location[0] != url
        }

    def _observe_trunk(self, url, status):
        trunk_state = (
            status.get("trunk_key"),
            status.get("bng_height"),
            status.get("bng_block_hash"),
            status.get("context_size"),
        )
        previous_state = self._trunk_states.get(url)
        if previous_state is not None and previous_state != trunk_state:
            self._forget_url_branches(url)
        self._trunk_states[url] = trunk_state

    def _remember_branch(self, url, block_hash, branch_key):
        branch = self._request(url, "GET", f"branches/{branch_key}")
        self._branches[(url, block_hash)] = (branch_key, branch)

    def _branch_is_current(self, url, branch_key, expected):
        try:
            branch = self._request(url, "GET", f"branches/{branch_key}")
        except HTTPError as error:
            if error.code == 404:
                return False
            raise
        return branch == expected and not branch["orphan"]

    @staticmethod
    def _header(node, block_hash):
        return node.getblockheader(block_hash)

    def _common_ancestor(self, node, left_hash, right_hash):
        left = self._header(node, left_hash)
        right = self._header(node, right_hash)

        while left["height"] > right["height"]:
            left = self._header(node, left["previousblockhash"])
        while right["height"] > left["height"]:
            right = self._header(node, right["previousblockhash"])
        while left["hash"] != right["hash"]:
            left = self._header(node, left["previousblockhash"])
            right = self._header(node, right["previousblockhash"])
        return left

    def _replay_header(self, node, url, branch_key, block_hash, status):
        header = self._header(node, block_hash)
        payload = {
            "payload_hex": node.getblockheader(block_hash, False),
            "energy_difficulty": int(header["bits"], 16),
            "context_size_difficulty": header["major_work_ctx_size"],
            "injection_rounds_difficulty": header["minor_work_rounds"],
            "clone_from": branch_key,
            "keep_branch": True,
            "expect_height": status["bng_height"],
            "expect_block_hash": status["bng_block_hash"],
        }
        result = self._request(url, "POST", "crypto/cta_sha256", payload)
        if not result["branch_kept"]:
            raise AssertionError("CTAM did not retain a replayed functional-test branch")
        return result["branch_key"]

    def _materialize_parent(self, node, url, status, parent_hash):
        tip_hash = status["bng_block_hash"]
        tip = self._header(node, tip_hash)
        parent = self._header(node, parent_hash)
        common = self._common_ancestor(node, tip_hash, parent_hash)
        if common["height"] == 0:
            raise AssertionError(
                f"cannot materialize parent {parent_hash}: its fork from CTAM trunk "
                f"{tip_hash} predates the first checkpointed block"
            )

        created = self._request(
            url,
            "POST",
            "branches",
            {
                "expect_height": status["bng_height"],
                "expect_block_hash": tip_hash,
            },
        )
        branch_key = created["new_branch_key"]
        self._request(
            url,
            "POST",
            f"branches/{branch_key}/rewind",
            {
                "tip_height": status["bng_height"],
                "tip_block_hash": tip_hash,
                "tip_context_size": tip["major_work_ctx_size"],
                "back_to_height": common["height"],
                "back_to_block_hash": common["hash"],
                "back_to_context_size": common["major_work_ctx_size"],
                "num_of_commits": status["bng_height"] - common["height"],
            },
        )

        replay_hashes = []
        cursor = parent
        while cursor["hash"] != common["hash"]:
            replay_hashes.append(cursor["hash"])
            cursor = self._header(node, cursor["previousblockhash"])

        for replay_hash in reversed(replay_hashes):
            old_branch_key = branch_key
            branch_key = self._replay_header(
                node,
                url,
                old_branch_key,
                replay_hash,
                status,
            )
            self._request(url, "DELETE", f"branches/{old_branch_key}")

        self._remember_branch(url, parent_hash, branch_key)
        return branch_key

    def _select_base(self, block):
        parent_hash = f"{block.hashPrevBlock:064x}"
        for node in self._live_nodes():
            url = self._urls[node.index]
            status = self._request(url, "GET", "status")
            self._observe_trunk(url, status)

            if status.get("bng_block_hash") == parent_hash:
                return url, None, status

            # CTAM's unlabelled zero state is the correct parent state for the
            # first post-genesis block (GIP-0004 genesis mapping).
            if (
                status.get("bng_height") is None
                and status.get("bng_block_hash") is None
                and node.getblockcount() == 0
                and node.getblockhash(0) == parent_hash
            ):
                return url, None, status

            retained = self._branches.get((url, parent_hash))
            if retained is not None:
                branch_key, expected = retained
                if self._branch_is_current(url, branch_key, expected):
                    return url, branch_key, status
                del self._branches[(url, parent_hash)]

            if status.get("bng_block_hash") is not None:
                try:
                    branch_key = self._materialize_parent(node, url, status, parent_hash)
                    return url, branch_key, status
                except JSONRPCException:
                    pass

        raise AssertionError(f"no node with a CTAM backend knows parent {parent_hash}")

    def solve(self, block):
        self._drain_tip_commits()
        url, clone_from, status = self._select_base(block)

        payload = {
            "payload_hex": block._serialize_header().hex(),
            "nonce_offset": NONCE_OFFSET,
            "nonce_start": block.nNonce,
            "nonce_end": MAX_NONCE,
            "energy_difficulty": block.nBits,
            "context_size_difficulty": block.nMajorWorkCtxSize,
            "injection_rounds_difficulty": block.nMinorWorkRounds,
            "keep_branch": True,
        }
        if clone_from is not None:
            payload["clone_from"] = clone_from
        if status.get("bng_height") is not None:
            payload["expect_height"] = status["bng_height"]
            payload["expect_block_hash"] = status["bng_block_hash"]

        job = self._request(url, "POST", "mining", payload)
        deadline = time.monotonic() + 60
        while job["status"] == "running" and time.monotonic() < deadline:
            time.sleep(0.01)
            job = self._request(url, "GET", f"mining/{job['job_id']}")

        if job["status"] == "running":
            self._request(url, "POST", f"mining/{job['job_id']}/stop")
            raise AssertionError(f"CTAM mining job {job['job_id']} did not finish within 60 seconds")
        if job["status"] != "completed":
            raise AssertionError(f"CTAM mining job {job['job_id']} ended as {job['status']}: {job.get('error')}")
        if not job["found"]:
            raise AssertionError(f"CTAM exhausted the nonce range for header parent {block.hashPrevBlock:064x}")
        if not job["branch_kept"]:
            raise AssertionError("CTAM did not retain the winning functional-test branch")

        block.nNonce = job["winning_nonce"]
        self._remember_branch(url, block.hash_hex, job["branch_key"])


_solver = CtamBlockSolver()


def configure_ctam_block_solver(nodes, urls):
    _solver.configure(nodes, urls)


def solve_ctam_block(block):
    _solver.solve(block)
