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
 * CTAM trunk identity (CTAM-0008, shipped in CTAM 0.7.0).
 *
 * A `CtamTrunkHash` names a *state of the CTAM trunk*. It chains on every
 * commit -- checkpointed or not -- and on nothing else, so it never repeats,
 * and the sequence a CTAM server reports is the sequence of trunk mutations it
 * performed.
 *
 * BNG can compute exactly one value of it: S0, the initial state, derived from
 * public configuration by ComputeCtamS0() below. Every later value depends on
 * the branch overlays that were committed, which only a CTAM server that
 * replayed the same blocks has. So BNG caches and compares those; it must never
 * try to derive one, and must not name rewind targets by hash -- rewind lineage
 * is (height, block_hash) and stays that way.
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
 * a reversal exactly where the CTAM/BNG digest byte-order bug used to live, and
 * a reversed S0 fails to compare equal with no indication of why. A distinct
 * type with its own hex helpers makes that mistake unwriteable.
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
 * S0 -- the identity of a trunk with no commits since its last reset.
 *
 *   TaggedHash("BNG/CTAM/TrunkS0/1",
 *              context_size:u64le || resize_seed_blob_sha256[32]
 *              || seed_empty_trunk:u8)
 *
 * `context_size` is encoded as 8 bytes little-endian even though BNG carries it
 * as a uint32_t: the preimage width is fixed by the contract, not by the local
 * field type.
 *
 * `seed_empty_trunk` is not decorative. It selects whether a fresh trunk is
 * filled from the seed blob or zeroed (`always_preseed_random_state` on the
 * server), so two nodes with the same blob and opposite settings hold
 * materially different initial trunks. Without this input they would compute an
 * identical S0 and the divergence would stay silent -- which is the exact bug
 * this identity exists to catch.
 */
CtamTrunkHash ComputeCtamS0(std::string_view tag,
                            uint32_t context_size,
                            const CtamTrunkHash& resize_seed_blob_sha256,
                            bool seed_empty_trunk);

//! The tag CTAM 0.7.0 uses. Chain parameters carry their own copy
//! (`Consensus::Params::ctam_trunk_s0_tag`); this is the default they are
//! initialised to and the value the cross-repo fixed vectors are stated
//! against. Prefer the chain parameter at every call site that has one.
inline constexpr std::string_view CTAM_TRUNK_S0_TAG_V1{"BNG/CTAM/TrunkS0/1"};

#endif // BITCOIN_CRYPTO_CTAM_TRUNK_IDENTITY_H
