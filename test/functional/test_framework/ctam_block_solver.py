#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""CTA-SHA256 block solving for Python-built functional-test blocks.

A block's id is its CTA-SHA256 digest against its parent's context, so it is
known only once a ctam server has hashed the header. The ctam 1.0 server keeps
every block it has connected and never moves one, which leaves the solver three
calls:

- ``POST /mine`` over a nonce range solves a header,
- ``POST /mine`` with ``nonce_start == nonce_end`` hashes one header and stores
  nothing, which names a header whose digest meets its target,
- ``POST /blocks/connect`` connects a parent the server lacks, after
  ``GET /blocks/{hash}/context`` has answered 404 for it.

A parent is connected the way a node connects missing lineage: walk back until
the server answers for an ancestor, then connect the headers from there, oldest
first. A parent that no node holds is one this solver solved and the test has
not submitted, and its header is taken from the solver's own record.

A header whose digest misses its target has no id ctam will name: ``POST
/mine`` answers ``found: false`` and a connect is refused ``bad-pow``, neither
with a digest. Asking for such a header's id is an error.
"""

from __future__ import annotations

import pathlib
import sys
import threading
import time

from test_framework.authproxy import JSONRPCException

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "ctam"))
from ctam_server_bootstrap import (  # noqa: E402
    CtamRefused,
    ctam_connect,
    ctam_context,
    ctam_mine,
)

MAX_NONCE = 0xFFFFFFFF
#: Nonces per `POST /mine`; the call returns only once its range is exhausted,
#: so the range is sized to finish well inside the HTTP timeout.
MINE_RANGE = 1 << 16
#: How long to wait out `already-mining`, which a node's own mining RPC causes
#: while it runs on the same server.
BUSY_TIMEOUT = 60


class CtamNoBlockId(AssertionError):
    """The header's digest misses its target, so no ctam server names an id for it."""


class _ParentNotFound(Exception):
    """A header is known neither to a node nor to this solver."""


class CtamBlockSolver:
    """Mine and name Python-built headers on the nodes' ctam servers."""

    def __init__(self):
        self._nodes = []
        self._urls = {}
        # {block id: (header hex, parent id)} for every header this solver
        # solved, so its children can be solved before the test submits it.
        self._solved = {}
        # {header hex: block id}. A digest is a property of the header bytes and
        # its parent's context, so it stays true across a reconfigure.
        self._ids = {}
        self._thread_rpc = threading.local()

    def configure(self, nodes, urls):
        self._nodes = list(nodes)
        self._urls = dict(urls)
        self._solved.clear()
        # A restarted node listens on the same URL behind a new process, so the
        # per-thread connections opened against the old one are dead.
        self._thread_rpc = threading.local()

    def _live_nodes(self):
        return [node for node in self._nodes if node.running and node.index in self._urls]

    def _rpc(self, node):
        """An RPC handle for `node` that the calling thread may use.

        `TestNode` holds one `http.client.HTTPConnection`, which is not
        thread-safe, and tests read `.hash_hex` from p2p callbacks on the
        network thread. The main thread keeps the node's own handle; every
        other thread gets its own connection, made once and kept.
        """
        if threading.current_thread() is threading.main_thread():
            return node
        if getattr(node, "use_cli", False) or not getattr(node, "url", None):
            return node

        handles = getattr(self._thread_rpc, "handles", None)
        if handles is None:
            handles = self._thread_rpc.handles = {}
        key = (node.index, node.url)
        handle = handles.get(key)
        if handle is None:
            # Imported here: test_framework.util imports this module's caller
            # chain at load time, and a top-level import closes the cycle.
            from test_framework.util import get_rpc_proxy

            handle = get_rpc_proxy(node.url, node.index, timeout=node.rpc_timeout,
                                   coveragedir=node.coverage_dir)
            handles[key] = handle
        return handle

    def _known_header(self, block_hash):
        """(header hex, parent id) for `block_hash`, from a node or this solver; None for genesis."""
        for node in self._live_nodes():
            rpc = self._rpc(node)
            try:
                verbose = rpc.getblockheader(block_hash)
                raw = rpc.getblockheader(block_hash, False)
            except JSONRPCException:
                continue
            return raw, verbose.get("previousblockhash")
        solved = self._solved.get(block_hash)
        if solved is not None:
            return solved
        raise _ParentNotFound(block_hash)

    def _ensure_connected(self, url, block_hash):
        """Connect `block_hash` and the lineage below it on the server at `url`."""
        missing = []
        cursor = block_hash
        while cursor is not None and ctam_context(url, cursor) is None:
            header_hex, parent = self._known_header(cursor)
            missing.append(header_hex)
            cursor = parent
        for header_hex in reversed(missing):
            try:
                ctam_connect(url, header_hex)
            except CtamRefused as refusal:
                if refusal.code != "already-connected":
                    raise

    def _server_for(self, parent_hash):
        """The URL of a live node's server holding `parent_hash`, connected there if need be."""
        declined = {}
        for node in self._live_nodes():
            url = self._urls[node.index]
            try:
                self._ensure_connected(url, parent_hash)
                return url
            except _ParentNotFound as missing:
                declined[node.index] = f"neither a node nor this solver has {missing.args[0]}"
            except CtamRefused as refusal:
                declined[node.index] = f"the server refused the lineage: {refusal}"
        detail = "; ".join(f"node{index}: {reason}" for index, reason in sorted(declined.items()))
        raise AssertionError(f"no ctam server can hold parent {parent_hash}" + (f" ({detail})" if detail else ""))

    @staticmethod
    def _mine(url, header_hex, nonce_start, nonce_end):
        deadline = time.monotonic() + BUSY_TIMEOUT
        while True:
            try:
                return ctam_mine(url, header_hex, nonce_start, nonce_end)
            except CtamRefused as refusal:
                if refusal.code != "already-mining" or time.monotonic() > deadline:
                    raise
                time.sleep(0.05)

    def solve(self, block):
        parent_hash = f"{block.hashPrevBlock:064x}"
        url = self._server_for(parent_hash)
        start = block.nNonce
        while start <= MAX_NONCE:
            end = min(start + MINE_RANGE - 1, MAX_NONCE)
            found = self._mine(url, block._serialize_header().hex(), start, end)
            if found["found"]:
                block.nNonce = found["nonce"]
                header_hex = block._serialize_header().hex()
                assert header_hex == found["header_hex"]
                self._ids[header_hex] = found["digest"]
                # A copy per solve: tests keep mutating and re-solving one
                # CBlock, and a block the node rejects still gets built on.
                self._solved[found["digest"]] = (header_hex, parent_hash)
                return
            start = end + 1
        raise AssertionError(f"ctam exhausted the nonce range for header parent {parent_hash}")

    def _id_from_node_index(self, header_hex, height):
        """The id a node already has for this header, or None.

        A BNG header carries its height, so a header on a node's active chain is
        found by asking for the block at that height and comparing the bytes.
        """
        for node in self._live_nodes():
            rpc = self._rpc(node)
            try:
                candidate = rpc.getblockhash(height)
                if rpc.getblockheader(candidate, False) == header_hex:
                    return candidate
            except JSONRPCException:
                continue
        return None

    def block_id(self, header):
        """`header`'s block id, as RPC prints it. Memoized on the header bytes."""
        header_hex = header._serialize_header().hex()
        cached = self._ids.get(header_hex)
        if cached is not None:
            return cached

        known = self._id_from_node_index(header_hex, header.nHeight)
        if known is None:
            parent_hash = f"{header.hashPrevBlock:064x}"
            url = self._server_for(parent_hash)
            hashed = self._mine(url, header_hex, header.nNonce, header.nNonce)
            if not hashed["found"]:
                raise CtamNoBlockId(
                    f"header at height {header.nHeight} on parent {parent_hash} misses its target, "
                    "and ctam names no id for a header that does")
            known = hashed["digest"]
        self._ids[header_hex] = known
        return known

    def invalidate_work(self, block):
        """Renonce `block` until its CTA-SHA256 digest misses its target.

        BNG's proof of work is the ctam digest, so a test that wants a
        `high-hash` rejection has to break the digest. A single-nonce
        `POST /mine` answers `found: false` exactly when it misses.
        """
        url = self._server_for(f"{block.hashPrevBlock:064x}")
        for nonce in range(block.nNonce, MAX_NONCE + 1):
            block.nNonce = nonce
            if not self._mine(url, block._serialize_header().hex(), nonce, nonce)["found"]:
                return
        raise AssertionError(f"every nonce meets the target for header parent {block.hashPrevBlock:064x}")


_solver = CtamBlockSolver()


def configure_ctam_block_solver(nodes, urls):
    _solver.configure(nodes, urls)


def solve_ctam_block(block):
    _solver.solve(block)


def invalidate_ctam_work(block):
    _solver.invalidate_work(block)


def block_pow_hash_hex(header):
    """A header's block id as RPC prints it."""
    return _solver.block_id(header)


def block_pow_hash_int(header):
    """A header's block id as the integer `deser_uint256()` would produce."""
    return int(_solver.block_id(header), 16)
