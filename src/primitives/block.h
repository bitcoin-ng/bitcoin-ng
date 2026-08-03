// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-2022 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_PRIMITIVES_BLOCK_H
#define BITCOIN_PRIMITIVES_BLOCK_H

#include <primitives/transaction.h>
#include <serialize.h>
#include <uint256.h>
#include <util/time.h>

#include <cstddef>
#include <cstdint>

static constexpr size_t BNG_HEADER_V2_SIZE = 119;
static constexpr size_t BNG_HEADER_V2_NONCE_OFFSET = 115;
//! Consensus floor for the memory dial, and the chainwork normalisation base
//! used by GetBlockProof().
static constexpr uint16_t BNG_MAJOR_WORK_CTX_SIZE_DEFAULT = 27;
//! Consensus maximum for the memory dial.
//!
//! This is a *consensus* bound, not a restatement of the CTAM daemon's physical
//! ceiling that happens to share the value. GetBlockProof() prices the memory
//! dial as `attempts << (nMajorWorkCtxSize - BNG_MAJOR_WORK_CTX_SIZE_DEFAULT)`,
//! so the shift width — and with it the headroom of the cumulative chainwork
//! sum — is only bounded because this maximum is enforced by every node. A
//! bound that lived in one daemon build would not be a bound at all. See
//! doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/fast-forward-vs-rewind-of-ctam-overlay.md
//! §7.4.
static constexpr uint16_t BNG_MAJOR_WORK_CTX_SIZE_MAX = 63;
static constexpr uint8_t BNG_MINOR_WORK_ROUNDS_MAX = 64;
static constexpr uint8_t BNG_MINOR_WORK_ROUNDS_FIXED = 16;

/** Nodes collect new transactions into a block, hash them into a hash tree,
 * and scan through nonce values to make the block's hash satisfy proof-of-work
 * requirements.  When they solve the proof-of-work, they broadcast the block
 * to everyone and the block is added to the block chain.  The first transaction
 * in the block is a special one that creates a new coin owned by the creator
 * of the block.
 */
class CBlockHeader
{
public:
    friend bool operator==(const CBlockHeader&, const CBlockHeader&) = default;

    // header
    int32_t nVersion;
    uint256 hashPrevBlock;
    uint256 hashMerkleRoot;
    uint256 hashHistoryMMRRoot;
    uint32_t nTime;
    uint32_t nBits;
    uint16_t nMajorWorkCtxSize;
    uint8_t nMinorWorkRounds;
    //! Absolute height this block *claims* to be at; genesis is 0.
    //!
    //! Consensus height always comes from the connected parent
    //! (pindexPrev->nHeight + 1); this field is checked against it
    //! ("bad-height" in ContextualCheckBlockHeader), never used instead of it.
    //! On a header that has not connected yet the value is an unverified,
    //! attacker-chosen uint32_t. See
    //! doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/add-block-height-into-header.md
    //! §2.2 and §5.4 for what may and may not read it.
    uint32_t nHeight;
    uint32_t nNonce;

    CBlockHeader()
    {
        SetNull();
    }

    // nHeight sits after the work fields and before nNonce so the nonce stays
    // the trailing 4 bytes of the payload: CTAM mining mutates a 4-byte window
    // at nonce_offset, and keeping that window trailing means the daemon side
    // changes by exactly one number it is already given.
    SERIALIZE_METHODS(CBlockHeader, obj)
    {
        READWRITE(obj.nVersion, obj.hashPrevBlock, obj.hashMerkleRoot, obj.hashHistoryMMRRoot, obj.nTime, obj.nBits, obj.nMajorWorkCtxSize, obj.nMinorWorkRounds, obj.nHeight, obj.nNonce);
    }

    void SetNull()
    {
        nVersion = 0;
        hashPrevBlock.SetNull();
        hashMerkleRoot.SetNull();
        hashHistoryMMRRoot.SetNull();
        nTime = 0;
        nBits = 0;
        nMajorWorkCtxSize = 0;
        nMinorWorkRounds = 0;
        nHeight = 0;
        nNonce = 0;
    }

    bool IsNull() const
    {
        return (nBits == 0);
    }

    NodeSeconds Time() const
    {
        return NodeSeconds{std::chrono::seconds{nTime}};
    }

    int64_t GetBlockTime() const
    {
        return (int64_t)nTime;
    }
};

//! SHA256d over the serialized header bytes. This identifies the CTAM
//! preimage, not a block: a block id additionally depends on the parent's CTAM
//! state. Use only for local deduplication and diagnostics; never persist or
//! relay it as a block id.
uint256 GetHeaderPreimageId(const CBlockHeader& header);

//! A header paired with the block id computed against its indexed parent.
//! This is the only form that may enter the block index.
struct HashedHeader {
    CBlockHeader header;
    uint256 pow_hash;
};


class CBlock : public CBlockHeader
{
public:
    // network and disk
    std::vector<CTransactionRef> vtx;

    // Memory-only flags for caching expensive checks
    mutable bool fChecked;                            // CheckBlock()
    mutable bool m_checked_witness_commitment{false}; // CheckWitnessCommitment()
    mutable bool m_checked_merkle_root{false};        // CheckMerkleRoot()

    CBlock()
    {
        SetNull();
    }

    CBlock(const CBlockHeader &header)
    {
        SetNull();
        *(static_cast<CBlockHeader*>(this)) = header;
    }

    SERIALIZE_METHODS(CBlock, obj)
    {
        READWRITE(AsBase<CBlockHeader>(obj), obj.vtx);
    }

    void SetNull()
    {
        CBlockHeader::SetNull();
        vtx.clear();
        fChecked = false;
        m_checked_witness_commitment = false;
        m_checked_merkle_root = false;
    }

    CBlockHeader GetBlockHeader() const
    {
        CBlockHeader block;
        block.nVersion           = nVersion;
        block.hashPrevBlock      = hashPrevBlock;
        block.hashMerkleRoot     = hashMerkleRoot;
        block.hashHistoryMMRRoot = hashHistoryMMRRoot;
        block.nTime              = nTime;
        block.nBits              = nBits;
        block.nMajorWorkCtxSize  = nMajorWorkCtxSize;
        block.nMinorWorkRounds   = nMinorWorkRounds;
        block.nHeight            = nHeight;
        block.nNonce             = nNonce;
        return block;
    }

    std::string ToString() const;
};

/** Describes a place in the block chain to another node such that if the
 * other node doesn't have the same branch, it can find a recent common trunk.
 * The further back it is, the further before the fork it may be.
 */
struct CBlockLocator
{
    /** Historically CBlockLocator's version field has been written to network
     * streams as the negotiated protocol version and to disk streams as the
     * client version, but the value has never been used.
     *
     * Hard-code to the highest protocol version ever written to a network stream.
     * SerParams can be used if the field requires any meaning in the future,
     **/
    static constexpr int DUMMY_VERSION = 70016;

    std::vector<uint256> vHave;

    CBlockLocator() = default;

    explicit CBlockLocator(std::vector<uint256>&& have) : vHave(std::move(have)) {}

    SERIALIZE_METHODS(CBlockLocator, obj)
    {
        int nVersion = DUMMY_VERSION;
        READWRITE(nVersion);
        READWRITE(obj.vHave);
    }

    void SetNull()
    {
        vHave.clear();
    }

    bool IsNull() const
    {
        return vHave.empty();
    }
};

#endif // BITCOIN_PRIMITIVES_BLOCK_H
