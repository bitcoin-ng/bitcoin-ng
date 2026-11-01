// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_CRYPTO_CTAM_MINING_H
#define BITCOIN_CRYPTO_CTAM_MINING_H

#include <vector>

class CBlockHeader;

//! The 119 bytes the CTAM server hashes: the header as it is serialized.
std::vector<unsigned char> SerializeCtamHeader(const CBlockHeader& header);

#endif // BITCOIN_CRYPTO_CTAM_MINING_H
