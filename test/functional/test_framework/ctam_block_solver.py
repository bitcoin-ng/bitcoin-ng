#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""CTA-SHA256 block solving for Python-built functional-test blocks."""

from __future__ import annotations

import json
import threading
import time
from urllib.error import HTTPError
from urllib.parse import urljoin
from urllib.request import Request, urlopen

from test_framework.authproxy import JSONRPCException


# Byte offset of nNonce in the 119-byte BNG header (BNG_HEADER_V2_NONCE_OFFSET).
NONCE_OFFSET = 115
MAX_NONCE = 0xFFFFFFFF

# Statuses that mean "this daemon cannot give you that parent right now", as
# opposed to a transport or protocol fault worth propagating:
#   409/404 - the trunk moved between the `GET /status` snapshot a branch was
#             built from and the request that used it. The node commits on its
#             own schedule, so this is ordinary concurrency; another sweep
#             re-reads the status and rebuilds.
#   422     - the daemon refused the rewind outright, e.g. the fork point sits
#             outside its retained runway. Another node may still hold it.
BASE_ATTEMPTS = 4
UNAVAILABLE_PARENT_STATUSES = frozenset({404, 409, 422})

# How many solved-block branches to keep alive on one CTAM server at a time.
#
# A solved block is speculative, so its winning branch is retained for its
# children to clone. Nothing ever asked the server to drop them again, so a test
# that mines N blocks in Python without submitting them left N branches resident
# -- and each is an overlay cloned from the last, so replay cost grows with the
# stack. Measured on feature_assumevalid, which chains 2100 such blocks: at
# depth ~1015 the daemon's own log shows a single-nonce job slowing from 14.4 to
# 5.5 attempts/second between two consecutive blocks, and the server closes the
# connection before the chain is built.
#
# Eviction is safe rather than merely cheap: an evicted parent is rebuilt on
# demand by _materialize_parent(), from the node's index or from this solver's
# own _solved records. The cap is least-recently-used, so the frontier of a
# chain being extended block by block is never the thing evicted, and a test
# that forks keeps every branch it is actually working across.
RETAINED_BRANCHES_PER_URL = 64


class _ParentNotFound(Exception):
    """A parent header is known neither to the node nor to this solver."""


def _http_error_body(error):
    """CTAM's typed error body, for an HTTPError whose status alone says little."""
    try:
        return error.read().decode("utf-8", "replace").strip()
    except Exception:
        return "<no body>"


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
        # {url: {height: trunk_hash}} -- every trunk state this solver has
        # observed, keyed by the BNG height the CTAM server was checkpointed at.
        #
        # A BNG block id is a CTA-SHA256 digest taken *against a trunk state*, so
        # a digest alone says nothing until the state behind it has a name. These
        # pairs are what let a test ask the question the suite could not ask
        # before CTAM 0.7.0: "is the trunk at height N in the same state it was
        # in at height N last time?" -- across a rewind, a restart, or a reindex.
        #
        # Free: these statuses are already being read for the invalidation check
        # in _observe_trunk().
        self._trunk_history = {}
        self._trunk_divergences = []
        self._solved = {}
        self._ids = {}
        self._thread_rpc = threading.local()

    def configure(self, nodes, urls):
        self._nodes = list(nodes)
        self._urls = dict(urls)
        self._branches.clear()
        self._node_tips.clear()
        self._trunk_states.clear()
        self._trunk_history.clear()
        self._trunk_divergences.clear()
        self._solved.clear()
        # A restarted node listens on the same URL behind a new process, so the
        # per-thread connections opened against the old one are dead. Dropping
        # the whole thread-local drops every thread's, not just this one's.
        self._thread_rpc = threading.local()
        # Deliberately not cleared: a digest is a property of the header bytes
        # and its parent's state, so it stays true across a reconfigure. Every
        # other cache here is about which daemon currently holds what.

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

    def _rpc(self, node):
        """An RPC handle for `node` that the calling thread may use.

        `TestNode` holds exactly one `http.client.HTTPConnection`, and that
        class is not thread-safe. Deriving a block id now costs RPCs (see
        `_id_from_node_index`), and a test is free to read `.hash_hex` from a
        p2p callback — `on_headers` and `on_cmpctblock` booking announced
        headers into a set is the standard upstream shape. Those callbacks run
        on the network thread. Reusing the connection while the main thread is
        mid-request raises `CannotSendRequest('Request-sent')`, which surfaces
        as the *p2p connection* dying rather than as an id lookup failing, so
        the test then fails somewhere unrelated on `assert self.is_connected`.

        The main thread keeps using the node's own handle; every other thread
        gets its own connection, made once and kept for the thread's life.
        """
        if threading.current_thread() is threading.main_thread():
            return node
        # use_cli nodes shell out per call and have no persistent connection to
        # collide over; node.url is None until the RPC handshake completes.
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

            handle = get_rpc_proxy(
                node.url,
                node.index,
                timeout=node.rpc_timeout,
                coveragedir=node.coverage_dir,
            )
            handles[key] = handle
        return handle

    def _drain_tip_commits(self):
        for node in self._live_nodes():
            rpc = self._rpc(node)
            rpc.syncwithvalidationinterfacequeue()

            url = self._urls[node.index]
            tip = rpc.getbestblockhash()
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
        # trunk_hash alone identifies the generation since CTAM-0008: it chains
        # on every commit -- checkpointed or not -- and never repeats. The other
        # three stay in the tuple because a divergence in any of them is worth
        # invalidating on even though the hash should already have moved.
        trunk_state = (
            status.get("trunk_hash"),
            status.get("bng_height"),
            status.get("bng_block_hash"),
            status.get("context_size"),
        )
        previous_state = self._trunk_states.get(url)
        if previous_state is not None and previous_state != trunk_state:
            self._forget_url_branches(url)
        self._trunk_states[url] = trunk_state

        height = status.get("bng_height")
        trunk_hash = status.get("trunk_hash")
        if height is not None and trunk_hash is not None:
            seen = self._trunk_history.setdefault(url, {})
            previous = seen.get(height)
            if previous is not None and previous != trunk_hash:
                # One height, two states. Not necessarily a bug -- a reorg
                # legitimately re-derives height N on a different branch -- but
                # it is precisely the observation that was impossible before
                # CTAM 0.7.0, so record it rather than silently overwriting.
                self._trunk_divergences.append((url, height, previous, trunk_hash))
            seen[height] = trunk_hash

    def trunk_history(self, node_index):
        """{height: trunk_hash} observed for this node's CTAM server.

        The T6 primitive. A rewind or a reindex that lands on a *different* state
        for the same height shows up as a changed value here -- which is a
        stronger claim than "the ids it produced were accepted", and the one that
        currently has no coverage anywhere.

        See doc/bng/gip/GIP-0003-dual-mining-difficulty/tests/trunk-hash-test-reaudit.md
        """
        return dict(self._trunk_history.get(self._urls[node_index], {}))

    def trunk_divergences(self):
        """Every (url, height, before, after) where one height took two states."""
        return list(self._trunk_divergences)

    def _remember_branch(self, url, block_hash, branch_key):
        branch = self._request(url, "GET", f"branches/{branch_key}")
        location = (url, block_hash)
        self._branches.pop(location, None)
        self._branches[location] = (branch_key, branch)
        self._evict_branches(url)

    def _evict_branches(self, url):
        """Drop this URL's oldest retained branches down to the cap.

        Insertion order is least-recently-used order: _remember_branch() and
        _branch_is_current() both re-insert on touch, so what falls off the
        front is what no recent solve has cloned from.
        """
        held = [location for location in self._branches if location[0] == url]
        for location in held[:max(0, len(held) - RETAINED_BRANCHES_PER_URL)]:
            branch_key, _ = self._branches.pop(location)
            try:
                self._request(url, "DELETE", f"branches/{branch_key}")
            except HTTPError as error:
                # Already gone -- committed, orphaned by a commit, or dropped
                # when the trunk moved. Nothing to release.
                if error.code != 404:
                    raise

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

    @staticmethod
    def _node_header(node, block_hash):
        """The node's header for `block_hash`, or None if its index lacks one."""
        try:
            return node.getblockheader(block_hash)
        except JSONRPCException:
            return None

    @staticmethod
    def _node_replay_fields(node, header):
        return {
            "payload_hex": node.getblockheader(header["hash"], False),
            "energy_difficulty": int(header["bits"], 16),
            "context_size_difficulty": header["major_work_ctx_size"],
            "injection_rounds_difficulty": header["minor_work_rounds"],
        }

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

    def _replay_header(self, url, branch_key, fields, status):
        payload = dict(fields)
        payload.update({
            "clone_from": branch_key,
            "keep_branch": True,
            "expect_height": status["bng_height"],
            "expect_block_hash": status["bng_block_hash"],
        })
        result = self._request(url, "POST", "crypto/cta_sha256", payload)
        if not result["branch_kept"]:
            raise AssertionError("CTAM did not retain a replayed functional-test branch")
        return result["branch_key"]

    def _materialize_parent(self, node, url, status, parent_hash):
        # Walk back from the parent across blocks the node's index cannot place
        # — one it rejected (a block whose time was too far ahead, say), or one
        # the test has not submitted yet — until reaching a header it knows.
        # Those replay from what this solver recorded when it mined them.
        local_replay = []
        anchor_hash = parent_hash
        while True:
            anchor = self._node_header(node, anchor_hash)
            if anchor is not None:
                break
            solved = self._solved.get(anchor_hash)
            if solved is None:
                raise _ParentNotFound(anchor_hash)
            local_replay.append(solved["fields"])
            anchor_hash = solved["previousblockhash"]

        tip_hash = status["bng_block_hash"]
        tip = self._header(node, tip_hash)
        common = self._common_ancestor(node, tip_hash, anchor_hash)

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
        # A fresh branch already sits at the trunk tip, so when the fork point
        # *is* the tip there is nothing to undo and the replay below just
        # extends it. Asking anyway is a zero-step rewind, which CTAM rejects
        # outright -- `422 back_to_height must be less than tip_height` -- and
        # the solver reported that as "no node knows this parent", which is both
        # wrong and the opposite of the truth: every node knew it.
        if common["height"] < status["bng_height"]:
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

        replay = []
        cursor = anchor
        while cursor["hash"] != common["hash"]:
            replay.append(self._node_replay_fields(node, cursor))
            cursor = self._header(node, cursor["previousblockhash"])
        replay.reverse()
        replay.extend(reversed(local_replay))

        for fields in replay:
            old_branch_key = branch_key
            branch_key = self._replay_header(url, old_branch_key, fields, status)
            self._request(url, "DELETE", f"branches/{old_branch_key}")

        self._remember_branch(url, parent_hash, branch_key)
        return branch_key

    def _select_base(self, block):
        parent_hash = f"{block.hashPrevBlock:064x}"
        declined = {}
        for attempt in range(BASE_ATTEMPTS):
            base = self._select_base_once(parent_hash, declined)
            if base is not None:
                return base
            if attempt + 1 < BASE_ATTEMPTS:
                # Let whatever the node was committing land before re-reading.
                time.sleep(0.05)

        # Say why each node came up short. Without this the failure is a bare
        # "nobody knows the parent", which is true of a daemon that never had
        # the block, a rewind past its retained runway and a trunk that moved
        # under the sweep alike — three quite different bugs.
        detail = "; ".join(f"node{index}: {reason}" for index, reason in sorted(declined.items()))
        raise AssertionError(
            f"no node with a CTAM backend knows parent {parent_hash}"
            + (f" ({detail})" if detail else "")
        )

    def _select_base_once(self, parent_hash, declined=None):
        """One sweep over the live nodes, or None if every one came up short.

        `declined` collects the last reason each node gave, for the error the
        caller raises once every attempt is spent.
        """
        if declined is None:
            declined = {}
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
                and self._rpc(node).getblockcount() == 0
                and self._rpc(node).getblockhash(0) == parent_hash
            ):
                return url, None, status

            retained = self._branches.get((url, parent_hash))
            if retained is not None:
                branch_key, expected = retained
                del self._branches[(url, parent_hash)]
                if self._branch_is_current(url, branch_key, expected):
                    # Re-insert at the back: this branch is in use, so it is the
                    # last thing the cap should evict.
                    self._branches[(url, parent_hash)] = retained
                    return url, branch_key, status

            if status.get("bng_block_hash") is None:
                declined[node.index] = "daemon trunk is unlabelled and the node is past genesis"
                continue

            try:
                branch_key = self._materialize_parent(node, url, status, parent_hash)
                return url, branch_key, status
            except _ParentNotFound as missing:
                declined[node.index] = f"neither the node nor this solver has {missing.args[0]}"
            except JSONRPCException as error:
                declined[node.index] = f"node RPC refused the walk back: {error}"
            except HTTPError as error:
                if error.code not in UNAVAILABLE_PARENT_STATUSES:
                    raise
                declined[node.index] = (
                    f"daemon returned {error.code} for {error.url}: {_http_error_body(error)}"
                )

        return None

    def solve(self, block):
        # The job carries `expect_height`/`expect_block_hash` from the `/status`
        # snapshot `_select_base()` read, so the trunk moving in between makes
        # the daemon answer 409 -- the same ordinary concurrency this module
        # already retries during base selection, one step later. The node
        # commits on its own schedule, so re-read the status and rebuild rather
        # than failing the test: a 409 here says the snapshot went stale, not
        # that the block cannot be mined.
        job = None
        for attempt in range(BASE_ATTEMPTS):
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

            try:
                job = self._request(url, "POST", "mining", payload)
                break
            except HTTPError as error:
                if error.code != 409 or attempt == BASE_ATTEMPTS - 1:
                    raise AssertionError(
                        f"CTAM refused the mining job for header parent "
                        f"{block.hashPrevBlock:064x} with {error.code}: {_http_error_body(error)}"
                    ) from error
                self._forget_url_branches(url)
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
        # The mining response already carries the digest of the winning header,
        # so record it before anything asks for `block.hash_hex` and pays for a
        # round trip to learn what we were just told.
        self._record_digest(block._serialize_header().hex(), job["digest_hex"])
        self._remember_branch(url, block.hash_hex, job["branch_key"])

        # Snapshot the solved header. Tests keep mutating and re-solving the
        # same CBlock, and a block the node rejects still gets built on, so the
        # record has to be an immutable copy taken per solve rather than the
        # live object.
        self._solved[block.hash_hex] = {
            "previousblockhash": f"{block.hashPrevBlock:064x}",
            "fields": {
                "payload_hex": block._serialize_header().hex(),
                "energy_difficulty": block.nBits,
                "context_size_difficulty": block.nMajorWorkCtxSize,
                "injection_rounds_difficulty": block.nMinorWorkRounds,
            },
        }

    def _record_digest(self, payload_hex, digest_hex):
        """Record a CTAM digest as the block id tests will read.

        `uint256` holds the digest in CTAM's byte order and prints it reversed
        (`src/node/ctam_miner.cpp`, `const uint256 solved_hash{replay.digest}`),
        so the id is the digest read backwards.
        """
        return self._record_id(payload_hex, bytes.fromhex(digest_hex)[::-1].hex())

    def _record_id(self, payload_hex, block_id):
        self._ids[payload_hex] = block_id
        return block_id

    def _id_from_node_index(self, payload_hex, header):
        """The id a node already has for this header, or None.

        A BNG header carries its own height, so a header on some node's active
        chain can be identified by asking that node for the block at that height
        and comparing the serialized headers. Exact — the header bytes either
        match or they do not — and it costs two RPCs instead of a CTAM rewind to
        the parent, which for a block a few hundred deep is not available at all.

        This is the common case by a wide margin: tests ask for the id of blocks
        they received from a node, and `wait_for_block()` re-reading a stale
        `last_message` asks about ones from much earlier in the chain.
        """
        for node in self._live_nodes():
            rpc = self._rpc(node)
            try:
                candidate = rpc.getblockhash(header.nHeight)
                if rpc.getblockheader(candidate, False) == payload_hex:
                    return candidate
            except JSONRPCException:
                continue
        return None

    def block_id(self, header):
        """`header`'s block id, as RPC prints it.

        The id is the proof-of-work hash (GIP-0003 `spec/03-block-identity.md`):
        the CTA-SHA256 digest of the header replayed against its parent's CTAM
        state. It cannot be derived from the header bytes alone, so this either
        finds a node that already knows the answer or has a daemon replay it —
        verify-and-forget on a throwaway branch, so asking for an id never moves
        the trunk or disturbs a retained branch.

        Memoized on the header bytes. Tests read `.hash_hex` inside `wait_until`
        predicates, and an unmemoized property would turn each poll into a
        daemon round trip.
        """
        payload_hex = header._serialize_header().hex()
        cached = self._ids.get(payload_hex)
        if cached is not None:
            return cached

        known = self._id_from_node_index(payload_hex, header)
        if known is not None:
            return self._record_id(payload_hex, known)

        self._drain_tip_commits()
        url, clone_from, status = self._select_base(header)
        payload = {
            "payload_hex": payload_hex,
            "energy_difficulty": header.nBits,
            "context_size_difficulty": header.nMajorWorkCtxSize,
            "injection_rounds_difficulty": header.nMinorWorkRounds,
            "keep_branch": False,
        }
        if clone_from is not None:
            payload["clone_from"] = clone_from
        if status.get("bng_height") is not None:
            payload["expect_height"] = status["bng_height"]
            payload["expect_block_hash"] = status["bng_block_hash"]

        result = self._request(url, "POST", "crypto/cta_sha256", payload)
        return self._record_digest(payload_hex, result["digest_hex"])

    def invalidate_work(self, block):
        """Renonce `block` until its CTA-SHA256 digest misses the energy target.

        BNG's proof of work is the CTAM digest, not the header's own SHA256d
        hash (GIP-0003), so a test that wants a `high-hash` rejection has to
        break the digest. Each candidate is a verify-and-forget: the digest is
        computed on a throwaway branch, leaving the trunk and the parent's
        retained branch untouched.
        """
        self._drain_tip_commits()
        url, clone_from, status = self._select_base(block)
        target = _compact_target(block.nBits)

        for nonce in range(block.nNonce, MAX_NONCE + 1):
            block.nNonce = nonce
            payload = {
                "payload_hex": block._serialize_header().hex(),
                "energy_difficulty": block.nBits,
                "context_size_difficulty": block.nMajorWorkCtxSize,
                "injection_rounds_difficulty": block.nMinorWorkRounds,
                "keep_branch": False,
            }
            if clone_from is not None:
                payload["clone_from"] = clone_from
            if status.get("bng_height") is not None:
                payload["expect_height"] = status["bng_height"]
                payload["expect_block_hash"] = status["bng_block_hash"]

            result = self._request(url, "POST", "crypto/cta_sha256", payload)
            if _digest_value(result["digest_hex"]) > target:
                return

        raise AssertionError(
            f"every nonce satisfies the CTAM energy target for header parent "
            f"{block.hashPrevBlock:064x}"
        )


def _compact_target(bits):
    """The 256-bit target value a compact `nBits` encodes.

    Mirrors arith_uint256::SetCompact(), which is what DigestMeetsTarget() in
    src/node/ctam_miner.cpp compares a CTAM digest against.
    """
    exponent = (bits >> 24) & 0xFF
    mantissa = bits & 0x007FFFFF
    if bits & 0x00800000 or mantissa == 0 or exponent == 0 or exponent > 32:
        raise AssertionError(f"nBits {bits:#010x} encodes an invalid CTAM target")

    if exponent <= 3:
        return mantissa >> (8 * (3 - exponent))
    return mantissa << (8 * (exponent - 3))


def _digest_value(digest_hex):
    """A CTA-SHA256 digest read as a little-endian 256-bit integer.

    This is Bitcoin Core's convention for a proof-of-work hash (UintToArith256),
    and since CTAM 0.5.1 it is what both the daemon's nonce-search stop condition
    and BNG's DigestMeetsTarget() use. Reading the digest big-endian here would
    make invalidate_work() hand back headers the node still accepts.
    """
    return int.from_bytes(bytes.fromhex(digest_hex), "little")


_solver = CtamBlockSolver()


def configure_ctam_block_solver(nodes, urls):
    _solver.configure(nodes, urls)


def ctam_trunk_history(node_index):
    """{height: trunk_hash} the solver has observed for this node's CTAM server."""
    return _solver.trunk_history(node_index)


def ctam_trunk_divergences():
    """Every (url, height, before, after) where one height took two trunk states."""
    return _solver.trunk_divergences()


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
