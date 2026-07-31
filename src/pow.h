// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_POW_H
#define BITCOIN_POW_H

#include <consensus/params.h>

#include <cstdint>

class CBlockHeader;
class CBlockIndex;
class uint256;
class arith_uint256;

enum class DualPowAdjustment {
    ENERGY,
    MEMORY,
};

/**
 * Convert nBits value to target.
 *
 * @param[in] nBits     compact representation of the target
 * @param[in] pow_limit PoW limit (consensus parameter)
 *
 * @return              the proof-of-work target or nullopt if the nBits value
 *                      is invalid (due to overflow or exceeding pow_limit)
 */
std::optional<arith_uint256> DeriveTarget(unsigned int nBits, const uint256 pow_limit);

unsigned int GetNextWorkRequired(const CBlockIndex* pindexLast, const CBlockHeader *pblock, const Consensus::Params&);
unsigned int CalculateNextWorkRequired(const CBlockIndex* pindexLast, int64_t nFirstBlockTime, const Consensus::Params&);

/** Return the difficulty dimension scheduled using the parent block's median time past. */
DualPowAdjustment GetDualPowAdjustment(const CBlockIndex* pindexPrev, const Consensus::Params&);

/** Return the required CTAM major context-size exponent for the next block. */
uint16_t GetNextCtamMajor(const CBlockIndex* pindexPrev, const Consensus::Params&);

/**
 * The complete work requirement for one block.
 *
 * GIP-0003 gives a block two difficulty dimensions plus a fixed round count, and
 * all three are peer-supplied claims when they arrive in a header. This tuple is
 * the *trusted* counterpart: it is fixed for a retarget period, established once
 * from chain state, and then compared against every header claiming to belong to
 * that period. Proof checking consumes it; it never rediscovers it from the
 * header being checked.
 */
struct WorkRequirements {
    uint32_t nBits;
    uint16_t nMajorWorkCtxSize;
    uint8_t nMinorWorkRounds;
};

/** Derive the trusted work requirement for the block following `pindexPrev`. */
WorkRequirements GetNextWorkRequirements(const CBlockIndex* pindexPrev, const CBlockHeader* pblock, const Consensus::Params&);

/** Check whether a block hash satisfies the proof-of-work requirement specified by nBits */
bool CheckProofOfWork(uint256 hash, unsigned int nBits, const Consensus::Params&);
bool CheckProofOfWorkImpl(uint256 hash, unsigned int nBits, const Consensus::Params&);

/**
 * The complete header proof check: bind every work field to the trusted period
 * requirement, then apply the numeric energy check to an externally computed
 * work hash.
 *
 * `work_hash` is a CTA-SHA256 digest obtained from the CTAM daemon, never
 * `CBlockHeader::GetHash()` — see doc/bng/consensus-rules.md §1. The caller must
 * have computed it using `expected.nMajorWorkCtxSize` and
 * `expected.nMinorWorkRounds`, not the header's own claims; the equality checks
 * here are what make those two statements the same thing.
 *
 * Pure: no chain access, no lock, no daemon.
 */
bool CheckHeaderProofOfWork(const CBlockHeader& header, const WorkRequirements& expected,
                            const uint256& work_hash, const Consensus::Params&);

/**
 * Return false if the proof-of-work requirement specified by new_nbits at a
 * given height is not possible, given the proof-of-work on the prior block as
 * specified by old_nbits.
 *
 * This function only checks that the new value is within a factor of 4 of the
 * old value for blocks at the difficulty adjustment interval, and otherwise
 * requires the values to be the same.
 *
 * Always returns true on networks where min difficulty blocks are allowed,
 * such as regtest/testnet.
 */
bool PermittedDifficultyTransition(const Consensus::Params& params, int64_t height, uint32_t old_nbits, uint32_t new_nbits);

#endif // BITCOIN_POW_H
