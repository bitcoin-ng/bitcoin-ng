// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <crypto/ctam_mining.h>

#include <crypto/common.h>
#include <primitives/block.h>
#include <streams.h>

#include <algorithm>
#include <stdexcept>
#include <vector>

std::vector<unsigned char> SerializeCtamHeader(const CBlockHeader& header)
{
    DataStream stream;
    stream << header;
    if (stream.size() != BNG_HEADER_V2_SIZE) {
        throw std::runtime_error("CTAM hashing requires a serialized BNG header");
    }
    std::vector<unsigned char> serialized(stream.size());
    std::copy(UCharCast(stream.data()), UCharCast(stream.data()) + stream.size(), serialized.begin());
    return serialized;
}
