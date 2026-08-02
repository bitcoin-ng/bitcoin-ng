// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-2022 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <pow.h>

#include <arith_uint256.h>
#include <chain.h>
#include <primitives/block.h>
#include <uint256.h>
#include <util/check.h>

#include <boost/multiprecision/cpp_int.hpp>

#include <algorithm>
#include <iterator>
#include <limits>
#include <vector>

namespace {
using boost::multiprecision::cpp_int;

cpp_int CppIntFromUint256LE(const uint256& value)
{
    cpp_int out;
    import_bits(out, value.begin(), value.end(), /*chunk_size=*/8, /*msb_first=*/false);
    return out;
}

arith_uint256 ArithFromCppIntLE(const cpp_int& value)
{
    std::vector<unsigned char> bytes;
    bytes.reserve(uint256::size());
    export_bits(value, std::back_inserter(bytes), /*chunk_size=*/8, /*msb_first=*/false);
    bytes.resize(uint256::size(), 0);

    uint256 out;
    std::copy(bytes.begin(), bytes.begin() + uint256::size(), out.begin());
    return UintToArith256(out);
}

arith_uint256 MulDiv(const arith_uint256& value, uint32_t mul, uint32_t div)
{
    cpp_int wide = CppIntFromUint256LE(ArithToUint256(value));
    wide *= mul;
    wide /= div;
    return ArithFromCppIntLE(wide);
}
} // namespace

DualPowAdjustment GetDualPowAdjustment(const CBlockIndex* pindexPrev, const Consensus::Params& params)
{
    assert(pindexPrev != nullptr);
    assert(params.dual_pow_week_seconds > 0);

    const int64_t parent_mtp{pindexPrev->GetMedianTimePast()};
    // Before the configured epoch, retain week-one (energy) semantics. This
    // also makes the rule well-defined for synthetic chains used by tests.
    const int64_t week_index{parent_mtp <= params.dual_pow_epoch ? 0 :
        (parent_mtp - params.dual_pow_epoch) / params.dual_pow_week_seconds};
    return week_index % 2 == 0 ? DualPowAdjustment::ENERGY : DualPowAdjustment::MEMORY;
}

unsigned int GetNextWorkRequired(const CBlockIndex* pindexLast, const CBlockHeader *pblock, const Consensus::Params& params)
{
    assert(pindexLast != nullptr);
    unsigned int nProofOfWorkLimit = UintToArith256(params.powLimit).GetCompact();

    // GIP-0003 freezes energy difficulty throughout memory-adjustment weeks,
    // including networks that otherwise permit temporary minimum-difficulty blocks.
    if (GetDualPowAdjustment(pindexLast, params) != DualPowAdjustment::ENERGY) {
        return pindexLast->nBits;
    }

    // Only change once per difficulty adjustment interval
    if ((pindexLast->nHeight+1) % params.DifficultyAdjustmentInterval() != 0)
    {
        if (params.fPowAllowMinDifficultyBlocks)
        {
            // Special difficulty rule for testnet:
            // If the new block's timestamp is more than 2* 10 minutes
            // then it MUST be a min-difficulty block.
            if (pblock->GetBlockTime() > pindexLast->GetBlockTime() + params.nPowTargetSpacing*2)
                return nProofOfWorkLimit;
            else
            {
                // Return the last non-special-min-difficulty-rules-block
                const CBlockIndex* pindex = pindexLast;
                while (pindex->pprev && pindex->nHeight % params.DifficultyAdjustmentInterval() != 0 && pindex->nBits == nProofOfWorkLimit)
                    pindex = pindex->pprev;
                return pindex->nBits;
            }
        }
        return pindexLast->nBits;
    }

    // Go back by what we want to be 14 days worth of blocks
    int nHeightFirst = pindexLast->nHeight - (params.DifficultyAdjustmentInterval()-1);
    assert(nHeightFirst >= 0);
    const CBlockIndex* pindexFirst = pindexLast->GetAncestor(nHeightFirst);
    assert(pindexFirst);

    return CalculateNextWorkRequired(pindexLast, pindexFirst->GetBlockTime(), params);
}

uint16_t GetNextCtamMajor(const CBlockIndex* pindexPrev, const Consensus::Params& params)
{
    assert(pindexPrev != nullptr);

    const uint16_t previous{std::max<uint16_t>(pindexPrev->nMajorWorkCtxSize, BNG_MAJOR_WORK_CTX_SIZE_DEFAULT)};
    if ((pindexPrev->nHeight + 1) % params.DifficultyAdjustmentInterval() != 0 ||
        params.fPowNoRetargeting ||
        GetDualPowAdjustment(pindexPrev, params) != DualPowAdjustment::MEMORY) {
        return previous;
    }

    const int first_height{pindexPrev->nHeight - static_cast<int>(params.DifficultyAdjustmentInterval() - 1)};
    assert(first_height >= 0);
    const CBlockIndex* pindexFirst{pindexPrev->GetAncestor(first_height)};
    assert(pindexFirst != nullptr);

    int64_t actual_timespan{pindexPrev->GetBlockTime() - pindexFirst->GetBlockTime()};
    actual_timespan = std::clamp(actual_timespan, params.nPowTargetTimespan / 4, params.nPowTargetTimespan * 4);

    // Context size is a base-2 exponent. Quantize the clamped timespan ratio
    // into whole exponent steps without floating-point consensus arithmetic.
    int delta{0};
    if (actual_timespan <= params.nPowTargetTimespan / 2) delta = 1;
    else if (actual_timespan >= params.nPowTargetTimespan * 2) delta = -1;

    // Clamp to the consensus range, not to the width of the field. The upper
    // bound is what keeps GetBlockProof()'s chainwork shift finite, and
    // CheckBlockHeader rejects anything above it, so the schedule must never
    // demand a value consensus would refuse.
    const int adjusted{std::clamp<int>(static_cast<int>(previous) + delta,
        BNG_MAJOR_WORK_CTX_SIZE_DEFAULT, BNG_MAJOR_WORK_CTX_SIZE_MAX)};
    return static_cast<uint16_t>(adjusted);
}

unsigned int CalculateNextWorkRequired(const CBlockIndex* pindexLast, int64_t nFirstBlockTime, const Consensus::Params& params)
{
    if (params.fPowNoRetargeting)
        return pindexLast->nBits;

    // Limit adjustment step
    int64_t nActualTimespan = pindexLast->GetBlockTime() - nFirstBlockTime;
    if (nActualTimespan < params.nPowTargetTimespan/4)
        nActualTimespan = params.nPowTargetTimespan/4;
    if (nActualTimespan > params.nPowTargetTimespan*4)
        nActualTimespan = params.nPowTargetTimespan*4;

    // Retarget
    const arith_uint256 bnPowLimit = UintToArith256(params.powLimit);
    arith_uint256 bnNew;

    // Special difficulty rule for Testnet4
    if (params.enforce_BIP94) {
        // Here we use the first block of the difficulty period. This way
        // the real difficulty is always preserved in the first block as
        // it is not allowed to use the min-difficulty exception.
        int nHeightFirst = pindexLast->nHeight - (params.DifficultyAdjustmentInterval()-1);
        const CBlockIndex* pindexFirst = pindexLast->GetAncestor(nHeightFirst);
        bnNew.SetCompact(pindexFirst->nBits);
    } else {
        bnNew.SetCompact(pindexLast->nBits);
    }

    // Retarget arithmetic is historically done in 256-bit and relies on the
    // powLimit being low enough to avoid overflow. BNG can use a much larger
    // powLimit (e.g. to allow a very easy genesis), so compute using wider
    // arithmetic when needed.
    const uint32_t actual_timespan{static_cast<uint32_t>(nActualTimespan)};
    const uint32_t target_timespan{static_cast<uint32_t>(params.nPowTargetTimespan)};
    if (bnNew.bits() > 224) {
        bnNew = MulDiv(bnNew, actual_timespan, target_timespan);
    } else {
        bnNew *= actual_timespan;
        bnNew /= target_timespan;
    }

    if (bnNew > bnPowLimit)
        bnNew = bnPowLimit;

    return bnNew.GetCompact();
}

// Check that on difficulty adjustments, the new difficulty does not increase
// or decrease beyond the permitted limits.
bool PermittedDifficultyTransition(const Consensus::Params& params, int64_t height, uint32_t old_nbits, uint32_t new_nbits)
{
    if (params.fPowAllowMinDifficultyBlocks) return true;

    if (height % params.DifficultyAdjustmentInterval() == 0) {
        int64_t smallest_timespan = params.nPowTargetTimespan/4;
        int64_t largest_timespan = params.nPowTargetTimespan*4;

        const arith_uint256 pow_limit = UintToArith256(params.powLimit);
        arith_uint256 observed_new_target;
        observed_new_target.SetCompact(new_nbits);

        // Calculate the largest difficulty value possible:
        arith_uint256 largest_difficulty_target;
        largest_difficulty_target.SetCompact(old_nbits);
        if (largest_difficulty_target.bits() > 224) {
            largest_difficulty_target = MulDiv(largest_difficulty_target, static_cast<uint32_t>(largest_timespan), static_cast<uint32_t>(params.nPowTargetTimespan));
        } else {
            largest_difficulty_target *= static_cast<uint32_t>(largest_timespan);
            largest_difficulty_target /= static_cast<uint32_t>(params.nPowTargetTimespan);
        }

        if (largest_difficulty_target > pow_limit) {
            largest_difficulty_target = pow_limit;
        }

        // Round and then compare this new calculated value to what is
        // observed.
        arith_uint256 maximum_new_target;
        maximum_new_target.SetCompact(largest_difficulty_target.GetCompact());
        if (maximum_new_target < observed_new_target) return false;

        // Calculate the smallest difficulty value possible:
        arith_uint256 smallest_difficulty_target;
        smallest_difficulty_target.SetCompact(old_nbits);
        if (smallest_difficulty_target.bits() > 224) {
            smallest_difficulty_target = MulDiv(smallest_difficulty_target, static_cast<uint32_t>(smallest_timespan), static_cast<uint32_t>(params.nPowTargetTimespan));
        } else {
            smallest_difficulty_target *= static_cast<uint32_t>(smallest_timespan);
            smallest_difficulty_target /= static_cast<uint32_t>(params.nPowTargetTimespan);
        }

        if (smallest_difficulty_target > pow_limit) {
            smallest_difficulty_target = pow_limit;
        }

        // Round and then compare this new calculated value to what is
        // observed.
        arith_uint256 minimum_new_target;
        minimum_new_target.SetCompact(smallest_difficulty_target.GetCompact());
        if (minimum_new_target > observed_new_target) return false;
    } else if (old_nbits != new_nbits) {
        return false;
    }
    return true;
}

WorkRequirements GetNextWorkRequirements(const CBlockIndex* pindexPrev, const CBlockHeader* pblock, const Consensus::Params& params)
{
    return {
        .nBits = GetNextWorkRequired(pindexPrev, pblock, params),
        .nMajorWorkCtxSize = GetNextCtamMajor(pindexPrev, params),
        // Fixed by consensus rather than retargeted. CheckBlockHeader already
        // rejects any other value context-free; carrying it in the tuple keeps
        // the work requirement complete in one place.
        .nMinorWorkRounds = BNG_MINOR_WORK_ROUNDS_FIXED,
    };
}

namespace {
/**
 * Shared core of the two batch prefilter entry points.
 *
 * Answers one question: does the height span [first_height, first_height +
 * header_count - 1] lie strictly inside the active tip's retarget period? If so
 * the tip's own requirement tuple describes that period, and the batch can be
 * measured against it.
 *
 * Every intermediate is int64_t. The parent-derived entry point feeds this an
 * index height, but the claimed-height one feeds it an attacker-chosen value
 * spanning the whole uint32_t range, and neither may wrap. A batch at least as
 * long as one whole period cannot fit strictly inside one, so rejecting those
 * up front is both meaningful and what bounds `last_height`.
 */
std::optional<WorkRequirements> ActiveTipPeriodWorkRequirements(
    int64_t first_height, size_t header_count, const CBlockIndex* active_tip,
    const Consensus::Params& params)
{
    if (active_tip == nullptr || header_count == 0 || first_height < 0 ||
        params.fPowAllowMinDifficultyBlocks) {
        return std::nullopt;
    }

    const int64_t interval{params.DifficultyAdjustmentInterval()};
    assert(interval > 0);
    if (header_count > static_cast<size_t>(std::numeric_limits<int64_t>::max()) ||
        static_cast<int64_t>(header_count) >= interval) {
        return std::nullopt;
    }

    const int64_t period_start{
        active_tip->nHeight - (static_cast<int64_t>(active_tip->nHeight) % interval)};
    const int64_t last_height{first_height + static_cast<int64_t>(header_count) - 1};
    if (first_height <= period_start || last_height >= period_start + interval) {
        return std::nullopt;
    }

    return WorkRequirements{
        .nBits = active_tip->nBits,
        .nMajorWorkCtxSize = std::max<uint16_t>(
            active_tip->nMajorWorkCtxSize, BNG_MAJOR_WORK_CTX_SIZE_DEFAULT),
        .nMinorWorkRounds = BNG_MINOR_WORK_ROUNDS_FIXED,
    };
}
} // namespace

std::optional<WorkRequirements> GetBranchPeriodWorkRequirementsForHeaderBatch(
    const CBlockIndex* first_parent, const CBlockIndex* active_tip,
    size_t header_count, const Consensus::Params& params)
{
    if (first_parent == nullptr) return std::nullopt;

    const std::optional<WorkRequirements> requirements{ActiveTipPeriodWorkRequirements(
        static_cast<int64_t>(first_parent->nHeight) + 1, header_count, active_tip, params)};
    if (!requirements) return std::nullopt;

    // The height span alone is not enough: two forks inside the same numbered
    // period hold different tuples if they crossed the boundary through
    // different blocks. Having a real parent, we can insist on the same
    // boundary ancestor and so return a tuple that is actually trusted.
    const int64_t interval{params.DifficultyAdjustmentInterval()};
    const int period_start{
        active_tip->nHeight - static_cast<int>(active_tip->nHeight % interval)};
    if (first_parent->nHeight < period_start ||
        first_parent->GetAncestor(period_start) != active_tip->GetAncestor(period_start)) {
        return std::nullopt;
    }

    return requirements;
}

std::optional<WorkRequirements> GetClaimedPeriodWorkRequirementsForHeaderBatch(
    uint32_t claimed_first_height, const CBlockIndex* active_tip,
    size_t header_count, const Consensus::Params& params)
{
    return ActiveTipPeriodWorkRequirements(
        static_cast<int64_t>(claimed_first_height), header_count, active_tip, params);
}

bool CheckHeaderProofOfWork(const CBlockHeader& header, const WorkRequirements& expected,
                            const Consensus::Params& params)
{
    if (header.nBits != expected.nBits ||
        header.nMajorWorkCtxSize != expected.nMajorWorkCtxSize ||
        header.nMinorWorkRounds != expected.nMinorWorkRounds) {
        return false;
    }

    return DeriveTarget(expected.nBits, params.powLimit).has_value();
}

bool CheckHeaderProofOfWork(const CBlockHeader& header, const WorkRequirements& expected,
                            const uint256& work_hash, const Consensus::Params& params)
{
    if (!CheckHeaderProofOfWork(header, expected, params)) return false;

    // expected.nBits, never header.nBits: the header's claim is only usable
    // because the header-only check above proved it equals the trusted value.
    return CheckProofOfWork(work_hash, expected.nBits, params);
}

// Bypasses the actual proof of work check during fuzz testing with a simplified validation checking whether
// the most significant bit of the last byte of the hash is set.
bool CheckProofOfWork(uint256 hash, unsigned int nBits, const Consensus::Params& params)
{
    if (EnableFuzzDeterminism()) return (hash.data()[31] & 0x80) == 0;
    return CheckProofOfWorkImpl(hash, nBits, params);
}

std::optional<arith_uint256> DeriveTarget(unsigned int nBits, const uint256 pow_limit)
{
    bool fNegative;
    bool fOverflow;
    arith_uint256 bnTarget;

    bnTarget.SetCompact(nBits, &fNegative, &fOverflow);

    // Check range
    if (fNegative || bnTarget == 0 || fOverflow || bnTarget > UintToArith256(pow_limit))
        return {};

    return bnTarget;
}

bool CheckProofOfWorkImpl(uint256 hash, unsigned int nBits, const Consensus::Params& params)
{
    auto bnTarget{DeriveTarget(nBits, params.powLimit)};
    if (!bnTarget) return false;

    // Check proof of work matches claimed amount
    if (UintToArith256(hash) > bnTarget)
        return false;

    return true;
}
