// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-2019 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <primitives/block.h>

#include <hash.h>
#include <tinyformat.h>

uint256 GetHeaderPreimageId(const CBlockHeader& header)
{
    return (HashWriter{} << header).GetHash();
}

std::string CBlock::ToString() const
{
    std::stringstream s;
    s << strprintf("CBlock(preimage=%s, ver=0x%08x, hashPrevBlock=%s, hashMerkleRoot=%s, hashHistoryMMRRoot=%s, nTime=%u, nBits=%08x, nHeight=%u, nNonce=%u, nMajorWorkCtxSize=%u, nMinorWorkRounds=%u, vtx=%u)\n",
        GetHeaderPreimageId(*this).ToString(),
        nVersion,
        hashPrevBlock.ToString(),
        hashMerkleRoot.ToString(),
        hashHistoryMMRRoot.ToString(),
        nTime, nBits, nHeight, nNonce,
        nMajorWorkCtxSize, nMinorWorkRounds,
        vtx.size());
    for (const auto& tx : vtx) {
        s << "  " << tx->ToString() << "\n";
    }
    return s.str();
}
