// Copyright (c) 2019-2020 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_INDEX_DISKTXPOS_H
#define BITCOIN_INDEX_DISKTXPOS_H

#include <flatfile.h>
#include <serialize.h>
#include <uint256.h>

struct CDiskTxPos : public FlatFilePos
{
    unsigned int nTxOffset{0}; // after header
    uint256 block_hash;

    SERIALIZE_METHODS(CDiskTxPos, obj)
    {
        READWRITE(AsBase<FlatFilePos>(obj), VARINT(obj.nTxOffset), obj.block_hash);
    }

    CDiskTxPos(const FlatFilePos &blockIn, unsigned int nTxOffsetIn, const uint256& block_hash_in) : FlatFilePos(blockIn.nFile, blockIn.nPos), nTxOffset(nTxOffsetIn), block_hash(block_hash_in) {
    }

    CDiskTxPos() = default;
};

#endif // BITCOIN_INDEX_DISKTXPOS_H
