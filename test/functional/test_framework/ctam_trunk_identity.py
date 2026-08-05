#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""CTAM trunk identity (CTAM-0008), for the functional suite.

A ``GET /status`` response carries **two** identities since CTAM 0.7.1, and they
answer different questions:

``network_s0_hash``
    Which network the server is on. ``S0``, a per-network constant derived from
    four fixed inputs -- domain tag, the pinned floor context size, the seed blob
    digest, and the blob-vs-zeros fill flag. Nothing the chain does moves it:
    not a resize, not a commit, not a reset, not a restart. This is the one value
    a client computes rather than observes, which is what makes it an identity.

``trunk_hash``
    Where that server's trunk is. Set to a reset origin, then chained one link
    per commit -- checkpointed or not -- so it never repeats, and the sequence a
    server reports is the sequence of trunk mutations it performed.

Two consequences for tests:

* **"Has anything been committed?" is** ``trunk_hash == network_s0_hash``, read
  off one response with nothing recomputed. It answers "nothing committed since
  the last reset", never "nothing ever committed" -- a reset reproduces the
  value. It is a statement about state, not about history.
* **"Is this our server?" needs the computed side**, :func:`compute_ctam_s0`,
  fed from this network's chain parameters and nothing from the response. A
  server on another network is entirely self-consistent -- its ``trunk_hash``
  equals its own ``network_s0_hash`` -- while deriving different block ids from
  the same headers. Only the computed comparison sees it.

Later ``trunk_hash`` values are not computable here: they depend on the branch
overlays committed, which only a CTAM server that replayed the same blocks has.

Why the suite needs this
------------------------
A BNG block id is a CTA-SHA256 digest taken *against a trunk state*, so a digest
alone is not a meaningful value -- ``(trunk state, digest)`` is. Until CTAM
0.7.0 there was no name for the first half, so a test could observe that a hash
was wrong but never that the state it was taken against was wrong. That made
"stale fixture" and "the node drove CTAM into the wrong state" produce identical
symptoms, and the cheaper diagnosis was always available.

See ``doc/bng/gip/GIP-0003-dual-mining-difficulty/tests/trunk-hash-test-reaudit.md``
for what to assert with this and in what order.

This is a **cross-repo contract** with ``ctam/src/state/identity.rs``. That file
is normative; the fixed vectors below are what keep the two honest, and they are
the same vectors the C++ side pins in ``ctam_trunk_identity_tests.cpp``.
"""

import hashlib
import struct

#: Domain-separation tag. Carries a version: CTAM bumps ``/1`` to ``/2`` if the
#: preimage encoding ever changes, so old and new values can never be confused.
CTAM_TRUNK_S0_TAG_V1 = b"BNG/CTAM/TrunkS0/1"

#: The protocol floor context size, and the one that goes into S0 -- never the
#: live ``context_size``. ``CTAM_S0_FLOOR_CONTEXT_SIZE`` in
#: ``src/crypto/ctam_trunk_identity.h``, ``machine::DEFAULT_CONTEXT_SIZE`` in
#: CTAM. GIP-0003 retargets the memory dial, so a value derived from the live
#: size would follow chain state and could not identify a network.
CTAM_S0_FLOOR_CONTEXT_SIZE = 27

#: SHA-256 of the shipped ``minrndseed.blob``, which every BNG network is pinned
#: to (``Consensus::Params::ctam_resize_seed_blob_sha256``).
BNG_RESIZE_SEED_BLOB_SHA256 = "b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1"

#: Whether a fresh trunk is filled from that blob rather than zeroed
#: (``always_preseed_random_state`` on the server). ``False`` because the
#: harness starts CTAM with **no config file**, and the server's own default is
#: ``False`` -- the shipped ``config.toml`` sets it ``True``, so a server started
#: with that config is not this network's server.
BNG_SEED_EMPTY_TRUNK = False


def tagged_hash(tag, msg):
    """BIP-340 tagged hash: SHA256(SHA256(tag) || SHA256(tag) || msg)."""
    tag_digest = hashlib.sha256(tag).digest()
    return hashlib.sha256(tag_digest + tag_digest + msg).digest()


def compute_ctam_s0(resize_seed_blob_sha256=BNG_RESIZE_SEED_BLOB_SHA256,
                    seed_empty_trunk=BNG_SEED_EMPTY_TRUNK, tag=CTAM_TRUNK_S0_TAG_V1,
                    floor_context_size=CTAM_S0_FLOOR_CONTEXT_SIZE):
    """This network's ``network_s0_hash``, as 64-character lowercase hex.

    Every argument is a per-network constant with a working default, so the
    ordinary call is ``compute_ctam_s0()``. Pass one explicitly only to build a
    *wrong* value on purpose, which is how the negative cases assert that an
    input is load-bearing.

    ``floor_context_size`` is encoded as 8 bytes little-endian regardless of its
    Python type: the preimage width is fixed by the contract. It is a parameter
    only so a test can perturb it; production code on both sides pins it, and a
    live context size must never be passed here.

    ``seed_empty_trunk`` is not decorative -- two servers with the same blob and
    opposite settings hold materially different initial trunks, and without this
    input they would compute an identical S0 while deriving different block ids.
    """
    msg = (struct.pack("<Q", floor_context_size)
           + bytes.fromhex(resize_seed_blob_sha256)
           + bytes([1 if seed_empty_trunk else 0]))
    return tagged_hash(tag, msg).hex()


def status_is_initial_state(status):
    """True iff a ``GET /status`` response reports a trunk at its initial state.

    Since CTAM 0.7.1 this is ``trunk_hash == network_s0_hash``, both values off
    the same response with nothing recomputed, plus S0's invariant: a trunk at
    the initial state carries no BNG checkpoint, because no block has been hashed
    into it. A reset clears the metadata and every commit moves ``trunk_hash``
    off the origin, so no server can report both -- one that does is
    self-contradictory, and refusing it is fail-closed.

    Note the two limits. It answers "nothing committed **since the last
    reset**", never "nothing ever committed". And it says nothing about *which
    network* the server is on: both sides of the comparison come from the server
    itself, so a foreign server passes. That question is
    :func:`status_is_this_networks_server`.
    """
    if status["trunk_hash"] != status["network_s0_hash"]:
        return False
    return status.get("bng_height") is None and status.get("bng_block_hash") is None


def status_is_this_networks_server(status):
    """True iff a ``GET /status`` response comes from a server on this network.

    Compares the reported ``network_s0_hash`` against S0 computed from this
    network's constants alone. Nothing here is read from the response, which is
    the point: a server configured for another network cannot produce a matching
    value whatever it reports about itself.

    Independent of the trunk's position, so it holds after any number of commits
    and resizes -- unlike CTAM 0.7.0's S0, which moved with the live context
    size and would have started failing at the first retarget.
    """
    return status["network_s0_hash"] == compute_ctam_s0()


def _self_check():
    """Cross-repo fixed vectors, from ``ctam/src/state/identity.rs``.

    Everything else in this module can be right while BNG and CTAM compute
    different values for the same state; these are what cannot. Run on import so
    a drift is a loud failure at the top of a test run rather than a puzzling
    mismatch deep inside one.
    """
    zero_blob = "00" * 32
    assert compute_ctam_s0(zero_blob, False) == \
        "6b0b2e812900329e7d5b3dc7f6549e23df9562584044e46b6210763662f3145c"
    assert compute_ctam_s0(zero_blob, True) == \
        "4454e501b10b6e7e0d9b342ea6deea4da13bdf708267c8b6e25e672411fe4e7f"
    # The two real network identities for the shipped blob. The first is what a
    # server started the way the harness starts one reports; the second is what
    # the shipped config.toml would produce, and is here so the pair stays
    # distinguishable.
    assert compute_ctam_s0() == \
        "c5a1b4c390b9a2a4ea261c1f77e236fea035c7cb5ac5cd57323891fb84dc0ad9"
    assert compute_ctam_s0(seed_empty_trunk=True) == \
        "d0b3eb3254f24b7f2854fe9c63614f8bf08009f825f48ab7c5462f9f36034ac7"


_self_check()
