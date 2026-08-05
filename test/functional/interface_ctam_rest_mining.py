#!/usr/bin/env python3
# Copyright (c) 2014-present The Bitcoin Core developers
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Exercise the planned BNG-to-CTAM mining client contract.

This test starts a sibling CTAM REST server, drives it through a small BNG-side
client wrapper, and verifies the job-oriented mining API plus the branch
invariant that matters for mining: only the winning branch is committed, and
CTAM clears all other branches when that commit happens.

It also smoke-tests the existing `/crypto/cta_sha256` endpoint as the first
mock external `csha256` implementation path.
"""

from __future__ import annotations

from contextlib import contextmanager
import json
import sys
import time
from pathlib import Path
from urllib.error import HTTPError, URLError
from urllib.parse import urljoin
from urllib.request import Request, urlopen

from test_framework.ctam_trunk_identity import (
    compute_ctam_s0,
    status_is_initial_state,
)
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "ctam"))
from ctam_server_bootstrap import (  # noqa: E402
    CtamUnavailable,
    check_ctam_available,
    port_in_use,
    start_ctam_server,
)


class CtamRestClient:
    def __init__(self, base_url: str):
        self.base_url = base_url if base_url.endswith("/") else f"{base_url}/"

    def request(self, method: str, path: str, payload=None):
        data = None
        headers = {}
        if payload is not None:
            data = json.dumps(payload).encode("utf-8")
            headers["content-type"] = "application/json"
        elif method == "POST":
            data = b""
            headers["content-type"] = "text/plain"
        req = Request(urljoin(self.base_url, path), data=data, headers=headers, method=method)
        with urlopen(req, timeout=5) as response:
            body = response.read()
            try:
                return json.loads(body.decode("utf-8"))
            except json.JSONDecodeError:
                return body

    def wait_for_server(self, retries: int = 80, delay: float = 0.25) -> bool:
        for _ in range(retries):
            try:
                health = self.health()
                if isinstance(health, dict) and health.get("test") == "ok":
                    return True
            except (HTTPError, URLError, TimeoutError):
                pass
            time.sleep(delay)
        return False

    def health(self):
        return self.request("GET", "health")

    def status(self):
        return self.request("GET", "status")

    def list_branches(self):
        return self.request("GET", "branches")

    def get_branch(self, branch_key: int):
        return self.request("GET", f"branches/{branch_key}")

    def create_branch(self):
        response = self.request("POST", "branches")
        return response["new_branch_key"]

    def commit_branch(self, branch_key: int):
        return self.request("POST", f"branches/{branch_key}/commit")

    def branch_cxor(self, branch_key: int, indices: list[int], context_size: int):
        payload = {
            "context_size": context_size,
            "stream": [self._bit_indices_to_stream_hex(indices, context_size)],
        }
        return self.request("POST", f"branches/{branch_key}/cxor", payload)

    def cta_sha256(
        self,
        *,
        payload_hex: str,
        energy_difficulty: int,
        major_ctam_difficulty_context_size: int,
        minor_ctam_difficulty_rounds: int,
        keep_branch: bool = False,
    ):
        return self.request(
            "POST",
            "crypto/cta_sha256",
            {
                "payload_hex": payload_hex,
                "energy_difficulty": energy_difficulty,
                "context_size_difficulty": major_ctam_difficulty_context_size,
                "injection_rounds_difficulty": minor_ctam_difficulty_rounds,
                "keep_branch": keep_branch,
            },
        )

    def start_mining_job(
        self,
        *,
        payload_hex: str,
        nonce_offset: int,
        nonce_start: int,
        nonce_end: int,
        energy_difficulty: int,
        major_ctam_difficulty_context_size: int,
        minor_ctam_difficulty_rounds: int,
        keep_branch: bool = False,
    ):
        return self.request(
            "POST",
            "mining",
            {
                "payload_hex": payload_hex,
                "nonce_offset": nonce_offset,
                "nonce_start": nonce_start,
                "nonce_end": nonce_end,
                "energy_difficulty": energy_difficulty,
                "context_size_difficulty": major_ctam_difficulty_context_size,
                "injection_rounds_difficulty": minor_ctam_difficulty_rounds,
                "keep_branch": keep_branch,
            },
        )

    def get_mining_job(self, job_id: str):
        return self.request("GET", f"mining/{job_id}")

    def stop_mining_job(self, job_id: str):
        return self.request("POST", f"mining/{job_id}/stop")

    def wait_for_mining_job(self, job_id: str, *, timeout: float = 5.0):
        deadline = time.monotonic() + timeout
        job = None
        while time.monotonic() < deadline:
            job = self.get_mining_job(job_id)
            if job["status"] in {"completed", "stopped", "failed"}:
                return job
            time.sleep(0.05)
        raise AssertionError(f"mining job {job_id} did not finish, last response={job}")

    @staticmethod
    def _bit_indices_to_stream_hex(indices: list[int], context_size: int) -> str:
        num_bits = 1 << context_size
        stream = bytearray((num_bits + 7) // 8)
        for index in indices:
            if index < 0 or index >= num_bits:
                raise ValueError(f"bit index {index} out of range for context_size={context_size}")
            byte_index = index // 8
            bit_index = index % 8
            stream[byte_index] |= 1 << bit_index
        return stream.hex()


class InterfaceCtamRestMiningTest(BitcoinTestFramework):
    CTAM_HOST = "127.0.0.1"
    CTAM_PORT = 8080

    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 0
        # This test drives a standalone CTAM daemon directly (no bitcoind
        # nodes), so there's nothing for the framework to auto-provision.
        self.ctam_auto_provision = False

    def skip_test_if_missing_module(self):
        try:
            check_ctam_available()
        except CtamUnavailable as exc:
            raise self.SkipTest(str(exc))
        if port_in_use(self.CTAM_HOST, self.CTAM_PORT):
            raise self.SkipTest(f"{self.CTAM_HOST}:{self.CTAM_PORT} is already in use")

    def setup_network(self):
        self.nodes = []

    @property
    def SkipTest(self):
        from test_framework.test_framework import SkipTest

        return SkipTest

    @contextmanager
    def _running_ctam_server(self):
        try:
            server = start_ctam_server(host=self.CTAM_HOST, port=self.CTAM_PORT)
        except CtamUnavailable as exc:
            raise AssertionError(str(exc))
        try:
            yield CtamRestClient(server.url)
        finally:
            server.stop()

    def _assert_http_error(self, callable_obj, expected_status: int):
        try:
            callable_obj()
        except HTTPError as error:
            assert_equal(error.code, expected_status)
            return
        raise AssertionError(f"expected HTTP {expected_status}")

    def run_test(self):
        with self._running_ctam_server() as ctam:
            self.log.info("Probe CTAM status and context size")
            health = ctam.health()
            assert_equal(health["test"], "ok")
            context_size = health["context_size"]
            status = ctam.status()
            assert_equal(status["status"], "running")
            # A freshly started CTAM server is at S0, and S0 is computable here
            # rather than taken on faith -- which also proves this server holds
            # this network's seed blob, since the blob digest and the
            # blob-vs-zeros fill are both S0 inputs.
            assert_equal(status["trunk_hash"], compute_ctam_s0(status["context_size"]))
            assert status_is_initial_state(status)
            assert_equal(status["branch_count"], 0)

            self.log.info("Smoke-test the mock external CTA-SHA256 endpoint")
            digest = ctam.cta_sha256(
                payload_hex="616263",
                energy_difficulty=0x207FFFFF,
                major_ctam_difficulty_context_size=context_size,
                minor_ctam_difficulty_rounds=16,
                keep_branch=False,
            )
            assert_equal(digest["branch_kept"], False)
            assert_equal(digest["injection_rounds_difficulty"], 16)
            assert_equal(len(digest["digest_hex"]), 64)

            self.log.info("Start and poll a CTAM /mining worker job over node-owned work bytes")
            header_bytes = bytearray(119)
            header_bytes[0:4] = (4).to_bytes(4, "little", signed=True)
            header_bytes[100:104] = (1_700_000_000).to_bytes(4, "little")
            header_bytes[104:108] = (0x207FFFFF).to_bytes(4, "little")
            header_bytes[108:110] = context_size.to_bytes(2, "little")
            header_bytes[110:111] = (16).to_bytes(1, "little")
            header_bytes[111:115] = (0).to_bytes(4, "little")  # nHeight
            header_bytes[115:119] = (0).to_bytes(4, "little")  # nNonce
            started = ctam.start_mining_job(
                payload_hex=header_bytes.hex(),
                nonce_offset=115,
                nonce_start=0,
                nonce_end=4095,
                energy_difficulty=0x207FFFFF,
                major_ctam_difficulty_context_size=context_size,
                minor_ctam_difficulty_rounds=16,
                keep_branch=False,
            )
            assert_equal(started["status"], "running")
            assert_equal(started["nonce_offset"], 115)
            assert_equal(started["energy_difficulty"], 0x207FFFFF)
            assert_equal(started["context_size_difficulty"], context_size)
            assert_equal(started["injection_rounds_difficulty"], 16)

            job = ctam.wait_for_mining_job(started["job_id"])
            assert_equal(job["status"], "completed")
            assert_equal(job["found"], True)
            assert 0 <= job["winning_nonce"] <= 4095
            assert_equal(len(job["digest_hex"]), 64)
            assert_equal(job["branch_kept"], False)

            self.log.info("Create two competing candidate branches from BNG-side code")
            winning_branch = ctam.create_branch()
            losing_branch = ctam.create_branch()
            assert_equal(len(ctam.list_branches()["branches"]), 2)

            self.log.info("Commit only the winning branch")
            commit_result = ctam.commit_branch(winning_branch)
            assert_equal(commit_result["status"], "committed")
            committed_status = ctam.status()
            # The identity is no longer the committed branch's key: since
            # CTAM-0008 it chains from the previous identity and a digest of the
            # committed delta. What a commit must do is move it, and move it off
            # S0 -- which is also what makes a returning branch's
            # parent_trunk_hash detect the generation change.
            assert committed_status["trunk_hash"] != status["trunk_hash"]
            assert not status_is_initial_state(committed_status)
            assert_equal(committed_status["branch_count"], 0)
            assert_equal(ctam.list_branches()["branches"], [])

            self.log.info("Ensure the losing branch was never committed")
            self._assert_http_error(lambda: ctam.get_branch(losing_branch), 404)
            self._assert_http_error(lambda: ctam.commit_branch(losing_branch), 409)


if __name__ == '__main__':
    InterfaceCtamRestMiningTest(__file__).main()
