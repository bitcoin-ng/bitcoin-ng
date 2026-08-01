// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_POW_H
#define BITCOIN_POW_H

#include <consensus/params.h>

#include <cstddef>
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
 * the *trusted* counterpart. Once established at a retarget boundary it is
 * fixed for descendants sharing that boundary state, subject to the network's
 * min-difficulty exception. Proof checking consumes it; it never rediscovers it
 * from the header being checked.
 */
struct WorkRequirements {
    uint32_t nBits;
    uint16_t nMajorWorkCtxSize;
    uint8_t nMinorWorkRounds;
};

/** Derive the trusted work requirement for the block following `pindexPrev`. */
WorkRequirements GetNextWorkRequirements(const CBlockIndex* pindexPrev, const CBlockHeader* pblock, const Consensus::Params&);

/**
 * Return the active tip's trusted requirement when every header in a connecting
 * batch is provably inside that same retarget period.
 *
 * The boundary block, a different period boundary ancestor, and networks with
 * per-block minimum difficulty return nullopt so callers do not turn uncertainty
 * into peer punishment.
 */
std::optional<WorkRequirements> GetBranchPeriodWorkRequirementsForHeaderBatch(
    const CBlockIndex* first_parent, const CBlockIndex* active_tip,
    size_t header_count, const Consensus::Params&);

/**
 * The same tuple lookup for a batch that connects to nothing we hold, selected
 * by the batch's own *claimed* first height (CBlockHeader::nHeight).
 *
 * The claim selects which of our own trusted tuples to test the batch against.
 * It is never a source of a tuple, and nothing derived from it is trusted:
 *
 *  - The returned tuple is the active tip's, established from our own index.
 *  - Unlike the parent-derived entry point above, no boundary-ancestor check is
 *    possible, so a batch on a fork that crossed the period boundary through a
 *    different block will be measured against the wrong tuple and fail. That is
 *    a *cannot tell*, not a proof of misbehaviour: a caller must NOT punish the
 *    peer for a failure here, or an attacker could get honest peers banned by
 *    feeding them headers with mis-stated heights.
 *  - A pass proves nothing new. ContextualCheckBlockHeader still runs the full
 *    check against the real tuple, including the CTA-SHA256 replay.
 *  - `claimed_first_height` is attacker-chosen across the whole uint32_t range.
 *    No caller may size an allocation, reservation or loop bound from it.
 *
 * See doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/add-block-height-into-header.md
 * §5.2b and §5.4, and only-partial-anti-DoS.md.
 */
std::optional<WorkRequirements> GetClaimedPeriodWorkRequirementsForHeaderBatch(
    uint32_t claimed_first_height, const CBlockIndex* active_tip,
    size_t header_count, const Consensus::Params&);

/** Check whether a block hash satisfies the proof-of-work requirement specified by nBits */
bool CheckProofOfWork(uint256 hash, unsigned int nBits, const Consensus::Params&);
bool CheckProofOfWorkImpl(uint256 hash, unsigned int nBits, const Consensus::Params&);

/**
 * Header-only half of the complete proof check.
 *
 * Bind every peer-supplied work field to a trusted period requirement and
 * reject an unusable energy target. This is pure and deliberately does not
 * claim to have checked a CTA-SHA256 digest.
 */
bool CheckHeaderProofOfWork(const CBlockHeader& header, const WorkRequirements& expected,
                            const Consensus::Params&);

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
