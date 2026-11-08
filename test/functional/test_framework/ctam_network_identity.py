#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""The ctam network identity, for the functional suite.

``GET /info`` carries ``network_s0_hash``: which network a ctam server is on.
It is derived from four fixed inputs -- a domain tag, the floor width, the seed
blob digest, and whether B_0 is the blob -- and nothing a chain does moves it.
A test compares it with :func:`compute_ctam_s0`, fed from this network's chain
parameters alone, so a server configured for another network cannot match
whatever it reports about itself.

This is a cross-repo contract with ``src/identity.rs`` of the ctam repository.
The fixed vectors below keep the two sides honest; the C++ side pins the same
ones in ``ctam_trunk_identity_tests.cpp``.
"""

import hashlib
import struct

#: Domain-separation tag. Carries a version: CTAM bumps ``/1`` to ``/2`` if the
#: preimage encoding ever changes, so old and new values can never be confused.
CTAM_TRUNK_S0_TAG_V1 = b"BNG/CTAM/TrunkS0/1"

#: The floor of ``nCtamMajorDiff``, and the width that goes into S0 -- never the
#: live n. ``CTAM_S0_FLOOR_CONTEXT_SIZE`` in ``src/crypto/ctam_trunk_identity.h``,
#: ``FLOOR_N`` in ctam's ``src/identity.rs``. GIP-0003 retargets the width, so a
#: value derived from the live n would follow chain state and could not
#: identify a network.
CTAM_S0_FLOOR_CONTEXT_SIZE = 27

#: SHA-256 of the shipped ``minrndseed.blob``, which every BNG network is pinned
#: to (``Consensus::Params::ctam_resize_seed_blob_sha256``).
BNG_RESIZE_SEED_BLOB_SHA256 = "b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1"

#: Whether B_0, the state genesis is hashed against, is initialized from that
#: blob rather than zeroed. It is, on every BNG network.
BNG_INIT_B0_WITH_RANDOM_BLOB_SEED = True


def tagged_hash(tag, msg):
    """BIP-340 tagged hash: SHA256(SHA256(tag) || SHA256(tag) || msg)."""
    tag_digest = hashlib.sha256(tag).digest()
    return hashlib.sha256(tag_digest + tag_digest + msg).digest()


def compute_ctam_s0(resize_seed_blob_sha256=BNG_RESIZE_SEED_BLOB_SHA256,
                    init_b0_with_random_blob_seed=BNG_INIT_B0_WITH_RANDOM_BLOB_SEED, tag=CTAM_TRUNK_S0_TAG_V1,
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

    ``init_b0_with_random_blob_seed`` is not decorative -- two servers with the
    same blob and opposite settings hold materially different B_0, and without
    this input they would compute an identical S0 while deriving different block
    ids.
    """
    msg = (struct.pack("<Q", floor_context_size)
           + bytes.fromhex(resize_seed_blob_sha256)
           + bytes([1 if init_b0_with_random_blob_seed else 0]))
    return tagged_hash(tag, msg).hex()


def _self_check():
    """Cross-repo fixed vectors, from ``src/identity.rs`` of the ctam repository.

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
    # The network identity for the shipped blob, B_0 the blob; and with B_0
    # zeroed, so the pair stays distinguishable.
    assert compute_ctam_s0() == \
        "d0b3eb3254f24b7f2854fe9c63614f8bf08009f825f48ab7c5462f9f36034ac7"
    assert compute_ctam_s0(init_b0_with_random_blob_seed=False) == \
        "c5a1b4c390b9a2a4ea261c1f77e236fea035c7cb5ac5cd57323891fb84dc0ad9"


_self_check()
