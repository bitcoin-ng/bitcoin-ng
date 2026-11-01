// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <crypto/ctam_trunk_identity.h>

#include <crypto/sha256.h>

#include <cstring>
#include <vector>

namespace {

//! Encode a value as a fixed 8-byte little-endian field.
//!
//! Fixed width, always. The contract has no native-width integers precisely
//! because a `usize` is 8 bytes on a 64-bit build and 4 on a 32-bit one, and
//! the same logical state must hash identically on both.
void PushU64LE(std::vector<unsigned char>& buf, uint64_t value)
{
    for (int i = 0; i < 8; ++i) {
        buf.push_back(static_cast<unsigned char>((value >> (8 * i)) & 0xff));
    }
}

//! Hex nibble, or -1. Accepts either case.
int HexDigit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

} // namespace

std::string CtamTrunkHashToHex(const CtamTrunkHash& hash)
{
    static const char* const digits{"0123456789abcdef"};
    std::string out;
    out.reserve(hash.size() * 2);
    for (const unsigned char byte : hash) {
        out.push_back(digits[byte >> 4]);
        out.push_back(digits[byte & 0x0f]);
    }
    return out;
}

std::optional<CtamTrunkHash> CtamTrunkHashFromHex(std::string_view hex)
{
    if (hex.size() != 64) return std::nullopt;
    CtamTrunkHash out{};
    for (size_t i = 0; i < out.size(); ++i) {
        const int hi{HexDigit(hex[2 * i])};
        const int lo{HexDigit(hex[2 * i + 1])};
        if (hi < 0 || lo < 0) return std::nullopt;
        out[i] = static_cast<unsigned char>((hi << 4) | lo);
    }
    return out;
}

CtamTrunkHash CtamTaggedHash(std::string_view tag, std::span<const unsigned char> msg)
{
    // BIP-340 construction: SHA256(SHA256(tag) || SHA256(tag) || msg).
    CtamTrunkHash tag_hash{};
    CSHA256()
        .Write(reinterpret_cast<const unsigned char*>(tag.data()), tag.size())
        .Finalize(tag_hash.data());

    CtamTrunkHash out{};
    CSHA256 hasher;
    hasher.Write(tag_hash.data(), tag_hash.size());
    hasher.Write(tag_hash.data(), tag_hash.size());
    if (!msg.empty()) hasher.Write(msg.data(), msg.size());
    hasher.Finalize(out.data());
    return out;
}

CtamTrunkHash ComputeCtamS0(std::string_view tag,
                            const CtamTrunkHash& resize_seed_blob_sha256,
                            bool init_b0_with_random_blob_seed)
{
    std::vector<unsigned char> buf;
    buf.reserve(8 + 32 + 1);
    // The floor, never the live context size: see CTAM_S0_FLOOR_CONTEXT_SIZE.
    PushU64LE(buf, CTAM_S0_FLOOR_CONTEXT_SIZE);
    buf.insert(buf.end(), resize_seed_blob_sha256.begin(), resize_seed_blob_sha256.end());
    buf.push_back(init_b0_with_random_blob_seed ? 1 : 0);
    return CtamTaggedHash(tag, buf);
}
