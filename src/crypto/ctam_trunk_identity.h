// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_CRYPTO_CTAM_TRUNK_IDENTITY_H
#define BITCOIN_CRYPTO_CTAM_TRUNK_IDENTITY_H

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

/**
 * CTAM trunk identity.
 *
 * A `CtamTrunkHash` is 32 bytes of hex on the wire, and the server reports two
 * of them on `GET /status`. They answer different questions and must not be
 * confused:
 *
 *  - `network_s0_hash` -- **S0, the network identity.** A per-network constant,
 *    invariant across resize, commit, reset and restart. This is the one value
 *    BNG computes rather than observes, by ComputeCtamS0() below, from chain
 *    parameters alone and before any connection exists.
 *  - `trunk_hash` -- **where the trunk is.** Set to a reset origin, then chained
 *    by every commit, checkpointed or not, so it never repeats and the sequence
 *    a server reports is the sequence of trunk mutations it performed.
 *
 * BNG cannot derive any `trunk_hash` other than at a freshly reset floor-sized
 * trunk, where the reset origin coincides with S0 -- the rest depend on the
 * branch overlays committed, which only a server that replayed the same blocks
 * has. So BNG caches and compares those, and must not name rewind targets by
 * hash: rewind lineage is (height, block_hash) and stays that way.
 *
 * The encoding here is a cross-repo contract with `ctam/src/state/identity.rs`.
 * That file is normative; the fixed vectors in the unit tests are what keeps the
 * two honest. See doc/ctam/api/08-data-models.md, "Trunk identity: the
 * cross-repo encoding".
 */
using CtamTrunkHash = std::array<unsigned char, 32>;

/**
 * Deliberately not uint256.
 *
 * uint256 carries Bitcoin's byte-order convention: ToString() and FromHex()
 * both reverse. CTAM's hex is plain first-byte-first. Reusing uint256 would put
 * a reversal on the CTAM/BNG boundary, and a reversed S0 fails to compare equal
 * with no indication of why. A distinct type with its own hex helpers makes
 * that mistake unwriteable.
 */

//! Lowercase hex, the wire and log representation. Always 64 characters.
std::string CtamTrunkHashToHex(const CtamTrunkHash& hash);

//! Parse 64 hex characters. Accepts either case -- CTAM's own from_hex does,
//! and a stricter reader here would be a gratuitous second opinion -- but
//! CtamTrunkHashToHex always emits lowercase. Returns nullopt on any other
//! length or a non-hex character.
std::optional<CtamTrunkHash> CtamTrunkHashFromHex(std::string_view hex);

//! BIP-340 tagged hash: SHA256(SHA256(tag) || SHA256(tag) || msg).
//! The doubled tag prefix is exactly one SHA-256 block.
CtamTrunkHash CtamTaggedHash(std::string_view tag, std::span<const unsigned char> msg);

/**
 * The protocol floor context size, which is the one that goes into S0.
 *
 * Pinned, and deliberately not the live `context_size`: GIP-0003 retargets the
 * memory dial, so a value derived from the live size would follow chain state
 * and could not identify a network -- the handshake would pass at startup and
 * begin failing at the first retarget between two correctly configured peers.
 *
 * `CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE` is the same number reached
 * from the difficulty side, and ctam_client.h static_asserts that the two agree
 * so a drift is a compile error rather than a handshake failure.
 */
inline constexpr uint32_t CTAM_S0_FLOOR_CONTEXT_SIZE{27};

/**
 * S0 -- this network's identity, as published by a CTAM server in
 * `GET /status.network_s0_hash`.
 *
 *   TaggedHash("BNG/CTAM/TrunkS0/1",
 *              CTAM_S0_FLOOR_CONTEXT_SIZE:u64le || resize_seed_blob_sha256[32]
 *              || seed_empty_trunk:u8)
 *
 * Every input is a per-network constant, which is what makes the result an
 * identity: BNG derives it from chain parameters before it has spoken to any
 * server, and a server on another network cannot produce a matching value
 * whatever it reports about itself. Never adopt the server's; compare against it.
 *
 * The floor size is encoded as 8 bytes little-endian even though BNG carries
 * context sizes as uint32_t: the preimage width is fixed by the contract, not
 * by the local field type.
 *
 * `seed_empty_trunk` is not decorative. It selects whether a fresh trunk is
 * filled from the seed blob or zeroed (`always_preseed_random_state` on the
 * server), so two nodes with the same blob and opposite settings hold
 * materially different initial trunks. Without this input they would compute an
 * identical S0 and the divergence would stay silent -- which is the exact bug
 * this identity exists to catch.
 */
CtamTrunkHash ComputeCtamS0(std::string_view tag,
                            const CtamTrunkHash& resize_seed_blob_sha256,
                            bool seed_empty_trunk);

//! The domain tag the CTAM server uses. Chain parameters carry their own copy
//! (`Consensus::Params::ctam_trunk_s0_tag`); this is the default they are
//! initialised to and the value the cross-repo fixed vectors are stated
//! against. Prefer the chain parameter at every call site that has one.
inline constexpr std::string_view CTAM_TRUNK_S0_TAG_V1{"BNG/CTAM/TrunkS0/1"};

#endif // BITCOIN_CRYPTO_CTAM_TRUNK_IDENTITY_H
