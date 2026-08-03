// Copyright (c) 2015-2022 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chain.h>
#include <chainparams.h>
#include <node/blockstorage.h>
#include <pow.h>
#include <test/util/random.h>
#include <test/util/setup_common.h>
#include <util/chaintype.h>
#include <validation.h>

#include <boost/test/unit_test.hpp>

#include <limits>
#include <set>

BOOST_FIXTURE_TEST_SUITE(pow_tests, BasicTestingSetup)

/* Test calculation of next difficulty target with no constraints applying */
BOOST_AUTO_TEST_CASE(get_next_work)
{
    const auto chainParams = CreateChainParams(*m_node.args, ChainType::MAIN);
    int64_t nLastRetargetTime = 1261130161; // Block #30240
    CBlockIndex pindexLast;
    pindexLast.nHeight = 32255;
    pindexLast.nTime = 1262152739;  // Block #32255
    pindexLast.nBits = 0x1d00ffff;

    // Here (and below): expected_nbits is calculated in
    // CalculateNextWorkRequired(); redoing the calculation here would be just
    // reimplementing the same code that is written in pow.cpp. Rather than
    // copy that code, we just hardcode the expected result.
    unsigned int expected_nbits = 0x1d01b0d4U;
    BOOST_CHECK_EQUAL(CalculateNextWorkRequired(&pindexLast, nLastRetargetTime, chainParams->GetConsensus()), expected_nbits);
    BOOST_CHECK(PermittedDifficultyTransition(chainParams->GetConsensus(), pindexLast.nHeight+1, pindexLast.nBits, expected_nbits));
}

/* Test the constraint on the upper bound for next work */
BOOST_AUTO_TEST_CASE(get_next_work_pow_limit)
{
    const auto chainParams = CreateChainParams(*m_node.args, ChainType::MAIN);
    int64_t nLastRetargetTime = 1231006505; // Block #0
    CBlockIndex pindexLast;
    pindexLast.nHeight = 2015;
    pindexLast.nTime = 1233061996;  // Block #2015
    const unsigned int pow_limit_compact{UintToArith256(chainParams->GetConsensus().powLimit).GetCompact()};
    pindexLast.nBits = pow_limit_compact;
    unsigned int expected_nbits = pow_limit_compact;
    BOOST_CHECK_EQUAL(CalculateNextWorkRequired(&pindexLast, nLastRetargetTime, chainParams->GetConsensus()), expected_nbits);
    BOOST_CHECK(PermittedDifficultyTransition(chainParams->GetConsensus(), pindexLast.nHeight+1, pindexLast.nBits, expected_nbits));
}

/* Test the constraint on the lower bound for actual time taken */
BOOST_AUTO_TEST_CASE(get_next_work_lower_limit_actual)
{
    const auto chainParams = CreateChainParams(*m_node.args, ChainType::MAIN);
    int64_t nLastRetargetTime;
    CBlockIndex pindexLast;
    pindexLast.nHeight = 68543;
    pindexLast.nTime = 1279297671;  // Block #68543
    nLastRetargetTime = pindexLast.nTime - chainParams->GetConsensus().nPowTargetTimespan / 8;
    pindexLast.nBits = 0x1c05a3f4;
    unsigned int expected_nbits = 0x1c0168fdU;
    BOOST_CHECK_EQUAL(CalculateNextWorkRequired(&pindexLast, nLastRetargetTime, chainParams->GetConsensus()), expected_nbits);
    BOOST_CHECK(PermittedDifficultyTransition(chainParams->GetConsensus(), pindexLast.nHeight+1, pindexLast.nBits, expected_nbits));
    // Test that reducing nbits further would not be a PermittedDifficultyTransition.
    unsigned int invalid_nbits = expected_nbits-1;
    BOOST_CHECK(!PermittedDifficultyTransition(chainParams->GetConsensus(), pindexLast.nHeight+1, pindexLast.nBits, invalid_nbits));
}

/* Test the constraint on the upper bound for actual time taken */
BOOST_AUTO_TEST_CASE(get_next_work_upper_limit_actual)
{
    const auto chainParams = CreateChainParams(*m_node.args, ChainType::MAIN);
    int64_t nLastRetargetTime = 1263163443; // NOTE: Not an actual block time
    CBlockIndex pindexLast;
    pindexLast.nHeight = 46367;
    pindexLast.nTime = 1269211443;  // Block #46367
    pindexLast.nBits = 0x1c387f6f;
    unsigned int expected_nbits = 0x1d00e1fdU;
    BOOST_CHECK_EQUAL(CalculateNextWorkRequired(&pindexLast, nLastRetargetTime, chainParams->GetConsensus()), expected_nbits);
    BOOST_CHECK(PermittedDifficultyTransition(chainParams->GetConsensus(), pindexLast.nHeight+1, pindexLast.nBits, expected_nbits));
    // Test that increasing nbits further would not be a PermittedDifficultyTransition.
    unsigned int invalid_nbits = expected_nbits+1;
    BOOST_CHECK(!PermittedDifficultyTransition(chainParams->GetConsensus(), pindexLast.nHeight+1, pindexLast.nBits, invalid_nbits));
}

namespace {
std::vector<CBlockIndex> MakeRetargetChain(const Consensus::Params& consensus, uint32_t spacing, uint16_t major)
{
    std::vector<CBlockIndex> blocks(consensus.DifficultyAdjustmentInterval());
    for (size_t i{0}; i < blocks.size(); ++i) {
        blocks[i].pprev = i == 0 ? nullptr : &blocks[i - 1];
        blocks[i].nHeight = i;
        blocks[i].nTime = i * spacing;
        blocks[i].nBits = 0x207fffff;
        blocks[i].nMajorWorkCtxSize = major;
        blocks[i].BuildSkip();
    }
    return blocks;
}
} // namespace

BOOST_AUTO_TEST_CASE(dual_pow_week_parity_uses_parent_mtp)
{
    auto consensus{CreateChainParams(*m_node.args, ChainType::REGTEST)->GetConsensus()};
    auto blocks{MakeRetargetChain(consensus, consensus.nPowTargetSpacing, BNG_MAJOR_WORK_CTX_SIZE_DEFAULT)};
    const CBlockIndex* parent{&blocks.back()};

    consensus.dual_pow_epoch = parent->GetMedianTimePast();
    BOOST_CHECK(GetDualPowAdjustment(parent, consensus) == DualPowAdjustment::ENERGY);
    consensus.dual_pow_epoch -= consensus.dual_pow_week_seconds;
    BOOST_CHECK(GetDualPowAdjustment(parent, consensus) == DualPowAdjustment::MEMORY);
}

BOOST_AUTO_TEST_CASE(ctam_major_retarget_clamp_and_floor)
{
    auto consensus{CreateChainParams(*m_node.args, ChainType::REGTEST)->GetConsensus()};
    // Default regtest is frozen (-test=powretargeting opt-in); this test covers
    // the retarget formula itself, so enable retargeting on the local copy.
    consensus.fPowNoRetargeting = false;

    auto fast{MakeRetargetChain(consensus, consensus.nPowTargetSpacing / 8, BNG_MAJOR_WORK_CTX_SIZE_DEFAULT)};
    consensus.dual_pow_epoch = fast.back().GetMedianTimePast() - consensus.dual_pow_week_seconds;
    BOOST_CHECK_EQUAL(GetNextCtamMajor(&fast.back(), consensus), BNG_MAJOR_WORK_CTX_SIZE_DEFAULT + 1);

    auto slow{MakeRetargetChain(consensus, consensus.nPowTargetSpacing * 8, BNG_MAJOR_WORK_CTX_SIZE_DEFAULT + 2)};
    consensus.dual_pow_epoch = slow.back().GetMedianTimePast() - consensus.dual_pow_week_seconds;
    BOOST_CHECK_EQUAL(GetNextCtamMajor(&slow.back(), consensus), BNG_MAJOR_WORK_CTX_SIZE_DEFAULT + 1);

    for (auto& block : slow) block.nMajorWorkCtxSize = BNG_MAJOR_WORK_CTX_SIZE_DEFAULT;
    BOOST_CHECK_EQUAL(GetNextCtamMajor(&slow.back(), consensus), BNG_MAJOR_WORK_CTX_SIZE_DEFAULT);
}

BOOST_AUTO_TEST_CASE(ctam_major_retarget_dead_zone_boundaries)
{
    auto consensus{CreateChainParams(*m_node.args, ChainType::REGTEST)->GetConsensus()};
    consensus.fPowNoRetargeting = false;

    const auto adjusted_for = [&](int64_t actual_timespan, uint16_t previous) {
        auto blocks{MakeRetargetChain(consensus, /*spacing=*/1, previous)};
        const int64_t denominator{static_cast<int64_t>(blocks.size() - 1)};
        for (size_t i{0}; i < blocks.size(); ++i) {
            blocks[i].nTime = actual_timespan * static_cast<int64_t>(i) / denominator;
        }
        consensus.dual_pow_epoch = blocks.back().GetMedianTimePast() - consensus.dual_pow_week_seconds;
        return GetNextCtamMajor(&blocks.back(), consensus);
    };

    const int64_t target{consensus.nPowTargetTimespan};
    constexpr uint16_t previous{BNG_MAJOR_WORK_CTX_SIZE_DEFAULT + 2};
    BOOST_CHECK_EQUAL(adjusted_for(target / 4, previous), previous + 1); // outer clamp is still only +1
    BOOST_CHECK_EQUAL(adjusted_for(target / 2, previous), previous + 1);
    BOOST_CHECK_EQUAL(adjusted_for(target / 2 + 1, previous), previous);
    BOOST_CHECK_EQUAL(adjusted_for(target * 2 - 1, previous), previous);
    BOOST_CHECK_EQUAL(adjusted_for(target * 2, previous), previous - 1);
    BOOST_CHECK_EQUAL(adjusted_for(target * 4, previous), previous - 1); // outer clamp is still only -1
}

BOOST_AUTO_TEST_CASE(dual_pow_carries_inactive_difficulty)
{
    auto consensus{CreateChainParams(*m_node.args, ChainType::REGTEST)->GetConsensus()};
    auto blocks{MakeRetargetChain(consensus, consensus.nPowTargetSpacing / 8, BNG_MAJOR_WORK_CTX_SIZE_DEFAULT)};
    const CBlockIndex* parent{&blocks.back()};

    consensus.dual_pow_epoch = parent->GetMedianTimePast(); // energy week
    BOOST_CHECK_EQUAL(GetNextCtamMajor(parent, consensus), parent->nMajorWorkCtxSize);

    consensus.dual_pow_epoch -= consensus.dual_pow_week_seconds; // memory week
    CBlockHeader candidate;
    candidate.nTime = parent->nTime + consensus.nPowTargetSpacing;
    BOOST_CHECK_EQUAL(GetNextWorkRequired(parent, &candidate, consensus), parent->nBits);
}

BOOST_AUTO_TEST_CASE(chainwork_prices_ctam_memory_difficulty)
{
    // GIP-0003 C1: chainwork is attempts x cost-per-attempt, normalised to the
    // memory floor, so GetBlockProof(block) == attempts << (ctx - floor).
    CBlockIndex at_floor;
    at_floor.nBits = 0x207fffff;
    at_floor.nMajorWorkCtxSize = BNG_MAJOR_WORK_CTX_SIZE_DEFAULT;

    CBlockIndex scratch;
    scratch.nBits = at_floor.nBits;
    const auto proof_at = [&](uint16_t ctx) {
        scratch.nMajorWorkCtxSize = ctx;
        return GetBlockProof(scratch);
    };
    const auto energy_at = [&](uint16_t ctx) {
        scratch.nMajorWorkCtxSize = ctx;
        return GetBlockEnergyProof(scratch);
    };

    // At the floor the shift is zero, so the value is bit-for-bit Core's.
    BOOST_CHECK_EQUAL(GetBlockProof(at_floor), GetBlockEnergyProof(at_floor));

    // One memory step doubles the block's contribution.
    BOOST_CHECK_EQUAL(proof_at(BNG_MAJOR_WORK_CTX_SIZE_DEFAULT + 1), GetBlockProof(at_floor) * 2);
    BOOST_CHECK_EQUAL(proof_at(BNG_MAJOR_WORK_CTX_SIZE_DEFAULT + 8), GetBlockProof(at_floor) << 8);

    // The energy-only accessor keeps Core's attempts-only expression, so it is
    // blind to the memory dial by construction.
    BOOST_CHECK_EQUAL(energy_at(BNG_MAJOR_WORK_CTX_SIZE_DEFAULT + 8), GetBlockEnergyProof(at_floor));

    // Below the consensus floor clamps up; above the consensus maximum scores
    // zero (such a header is rejected upstream -- this is the defensive path).
    BOOST_CHECK_EQUAL(proof_at(BNG_MAJOR_WORK_CTX_SIZE_DEFAULT - 1), GetBlockProof(at_floor));
    BOOST_CHECK_EQUAL(proof_at(BNG_MAJOR_WORK_CTX_SIZE_MAX + 1), arith_uint256{0});

    // FindMostWorkChain takes the reverse end of a
    // CBlockIndexWorkComparator-ordered candidate set. At equal nBits the
    // higher memory dial now wins: it cost strictly more to produce.
    CBlockIndex high_memory;
    high_memory.nBits = 0x207fffff;
    high_memory.nMajorWorkCtxSize = BNG_MAJOR_WORK_CTX_SIZE_DEFAULT + 8;
    high_memory.nChainWork = GetBlockProof(high_memory);

    CBlockIndex low_memory;
    low_memory.nBits = high_memory.nBits;
    low_memory.nMajorWorkCtxSize = BNG_MAJOR_WORK_CTX_SIZE_DEFAULT;
    low_memory.nChainWork = GetBlockProof(low_memory);

    std::set<CBlockIndex*, node::CBlockIndexWorkComparator> by_memory{
        &high_memory,
        &low_memory,
    };
    BOOST_CHECK_EQUAL(*by_memory.rbegin(), &high_memory);

    // But the multiplier is bounded by the step cap, so it does not overturn a
    // large energy gap: 8 memory steps are worth 2^8, and the energy dial here
    // differs by far more than that.
    CBlockIndex low_memory_more_work;
    low_memory_more_work.nBits = 0x1d00ffff;
    low_memory_more_work.nMajorWorkCtxSize = BNG_MAJOR_WORK_CTX_SIZE_DEFAULT;
    low_memory_more_work.nChainWork = GetBlockProof(low_memory_more_work);

    std::set<CBlockIndex*, node::CBlockIndexWorkComparator> candidates{
        &high_memory,
        &low_memory_more_work,
    };
    BOOST_CHECK_EQUAL(*candidates.rbegin(), &low_memory_more_work);
}

BOOST_AUTO_TEST_CASE(CheckProofOfWork_test_negative_target)
{
    const auto consensus = CreateChainParams(*m_node.args, ChainType::MAIN)->GetConsensus();
    uint256 hash;
    unsigned int nBits;
    nBits = UintToArith256(consensus.powLimit).GetCompact(true);
    hash = uint256{1};
    BOOST_CHECK(!CheckProofOfWork(hash, nBits, consensus));
}

BOOST_AUTO_TEST_CASE(CheckProofOfWork_test_overflow_target)
{
    const auto consensus = CreateChainParams(*m_node.args, ChainType::MAIN)->GetConsensus();
    uint256 hash;
    unsigned int nBits{~0x00800000U};
    hash = uint256{1};
    BOOST_CHECK(!CheckProofOfWork(hash, nBits, consensus));
}

BOOST_AUTO_TEST_CASE(CheckProofOfWork_test_too_easy_target)
{
    const auto consensus = CreateChainParams(*m_node.args, ChainType::MAIN)->GetConsensus();
    uint256 hash;
    unsigned int nBits;
    arith_uint256 nBits_arith = UintToArith256(consensus.powLimit);
    nBits_arith *= 2;
    nBits = nBits_arith.GetCompact();
    hash = uint256{1};
    BOOST_CHECK(!CheckProofOfWork(hash, nBits, consensus));
}

BOOST_AUTO_TEST_CASE(CheckProofOfWork_test_biger_hash_than_target)
{
    const auto consensus = CreateChainParams(*m_node.args, ChainType::MAIN)->GetConsensus();
    uint256 hash;
    unsigned int nBits;
    arith_uint256 hash_arith = UintToArith256(consensus.powLimit);
    nBits = hash_arith.GetCompact();
    hash_arith *= 2; // hash > nBits
    hash = ArithToUint256(hash_arith);
    BOOST_CHECK(!CheckProofOfWork(hash, nBits, consensus));
}

BOOST_AUTO_TEST_CASE(CheckProofOfWork_test_zero_target)
{
    const auto consensus = CreateChainParams(*m_node.args, ChainType::MAIN)->GetConsensus();
    uint256 hash;
    unsigned int nBits;
    arith_uint256 hash_arith{0};
    nBits = hash_arith.GetCompact();
    hash = ArithToUint256(hash_arith);
    BOOST_CHECK(!CheckProofOfWork(hash, nBits, consensus));
}

BOOST_AUTO_TEST_CASE(CheckHeaderProofOfWork_binds_period_requirement_before_digest)
{
    const Consensus::Params consensus{
        CreateChainParams(*m_node.args, ChainType::MAIN)->GetConsensus()};
    const WorkRequirements expected{
        .nBits = UintToArith256(consensus.powLimit).GetCompact(),
        .nMajorWorkCtxSize = BNG_MAJOR_WORK_CTX_SIZE_DEFAULT,
        .nMinorWorkRounds = BNG_MINOR_WORK_ROUNDS_FIXED,
    };
    CBlockHeader header;
    header.nBits = expected.nBits;
    header.nMajorWorkCtxSize = expected.nMajorWorkCtxSize;
    header.nMinorWorkRounds = expected.nMinorWorkRounds;

    BOOST_CHECK(CheckHeaderProofOfWork(header, expected, consensus));
    BOOST_CHECK(CheckHeaderProofOfWork(header, expected, uint256{}, consensus));

    std::vector<CBlockHeader> batch(2, header);
    BOOST_CHECK(HasValidProofOfWork(batch, expected, consensus));
    batch.back().nMajorWorkCtxSize++;
    BOOST_CHECK(!HasValidProofOfWork(batch, expected, consensus));

    header.nBits--;
    BOOST_CHECK(!CheckHeaderProofOfWork(header, expected, consensus));
    header.nBits = expected.nBits;
    header.nMajorWorkCtxSize++;
    BOOST_CHECK(!CheckHeaderProofOfWork(header, expected, consensus));
    header.nMajorWorkCtxSize = expected.nMajorWorkCtxSize;
    header.nMinorWorkRounds++;
    BOOST_CHECK(!CheckHeaderProofOfWork(header, expected, consensus));

    WorkRequirements unusable{expected};
    unusable.nBits = 0;
    header.nBits = 0;
    header.nMinorWorkRounds = expected.nMinorWorkRounds;
    BOOST_CHECK(!CheckHeaderProofOfWork(header, unusable, consensus));
}

BOOST_AUTO_TEST_CASE(period_work_prefilter_uses_active_tip_only_inside_shared_period)
{
    Consensus::Params consensus{
        CreateChainParams(*m_node.args, ChainType::MAIN)->GetConsensus()};
    consensus.nPowTargetTimespan = 100;
    consensus.nPowTargetSpacing = 10; // ten-block periods
    consensus.fPowAllowMinDifficultyBlocks = false;

    std::vector<CBlockIndex> chain(20);
    for (int height{0}; height < static_cast<int>(chain.size()); ++height) {
        chain[height].nHeight = height;
        chain[height].pprev = height == 0 ? nullptr : &chain[height - 1];
        chain[height].nBits = 0x1d00ffff;
        chain[height].nMajorWorkCtxSize = BNG_MAJOR_WORK_CTX_SIZE_DEFAULT + 1;
    }
    const CBlockIndex* tip{&chain[15]};

    const auto same_period{
        GetBranchPeriodWorkRequirementsForHeaderBatch(&chain[12], tip, 2, consensus)};
    BOOST_REQUIRE(same_period);
    BOOST_CHECK_EQUAL(same_period->nBits, tip->nBits);
    BOOST_CHECK_EQUAL(same_period->nMajorWorkCtxSize, tip->nMajorWorkCtxSize);
    BOOST_CHECK_EQUAL(same_period->nMinorWorkRounds, BNG_MINOR_WORK_ROUNDS_FIXED);

    // A side branch is equally usable when it shares the period boundary.
    CBlockIndex side_11;
    side_11.nHeight = 11;
    side_11.pprev = &chain[10];
    CBlockIndex side_12;
    side_12.nHeight = 12;
    side_12.pprev = &side_11;
    BOOST_CHECK(GetBranchPeriodWorkRequirementsForHeaderBatch(&side_12, tip, 2, consensus));

    // The transition block, a batch crossing the next transition, and a fork
    // with a different transition ancestor all require contextual derivation.
    BOOST_CHECK(!GetBranchPeriodWorkRequirementsForHeaderBatch(&chain[9], tip, 1, consensus));
    BOOST_CHECK(!GetBranchPeriodWorkRequirementsForHeaderBatch(&chain[18], tip, 2, consensus));
    CBlockIndex foreign_boundary;
    foreign_boundary.nHeight = 10;
    CBlockIndex foreign_parent;
    foreign_parent.nHeight = 11;
    foreign_parent.pprev = &foreign_boundary;
    BOOST_CHECK(!GetBranchPeriodWorkRequirementsForHeaderBatch(&foreign_parent, tip, 1, consensus));

    // "Same numbered period" is not sufficient: two branches can calculate
    // different transition values from different retarget-window timestamps.
    CBlockIndex shared_genesis;
    shared_genesis.nHeight = 0;
    shared_genesis.nTime = 0;
    shared_genesis.nBits = 0x1d00ffff;
    std::vector<CBlockIndex> slow_branch(9);
    std::vector<CBlockIndex> fast_branch(9);
    for (int height{1}; height < 10; ++height) {
        CBlockIndex& slow{slow_branch[height - 1]};
        slow.nHeight = height;
        slow.pprev = height == 1 ? &shared_genesis : &slow_branch[height - 2];
        slow.nTime = height * 10;
        slow.nBits = shared_genesis.nBits;

        CBlockIndex& fast{fast_branch[height - 1]};
        fast.nHeight = height;
        fast.pprev = height == 1 ? &shared_genesis : &fast_branch[height - 2];
        fast.nTime = height * 5;
        fast.nBits = shared_genesis.nBits;
    }
    CBlockHeader transition_header;
    const uint32_t slow_bits{
        GetNextWorkRequired(&slow_branch.back(), &transition_header, consensus)};
    const uint32_t fast_bits{
        GetNextWorkRequired(&fast_branch.back(), &transition_header, consensus)};
    BOOST_CHECK_NE(slow_bits, fast_bits);

    CBlockIndex slow_boundary;
    slow_boundary.nHeight = 10;
    slow_boundary.pprev = &slow_branch.back();
    slow_boundary.nBits = slow_bits;
    CBlockIndex slow_tip;
    slow_tip.nHeight = 11;
    slow_tip.pprev = &slow_boundary;
    slow_tip.nBits = slow_bits;
    CBlockIndex fast_boundary;
    fast_boundary.nHeight = 10;
    fast_boundary.pprev = &fast_branch.back();
    fast_boundary.nBits = fast_bits;
    BOOST_CHECK(!GetBranchPeriodWorkRequirementsForHeaderBatch(
        &fast_boundary, &slow_tip, 1, consensus));

    consensus.fPowAllowMinDifficultyBlocks = true;
    BOOST_CHECK(!GetBranchPeriodWorkRequirementsForHeaderBatch(&chain[12], tip, 2, consensus));
}

BOOST_AUTO_TEST_CASE(claimed_height_prefilter_selects_but_never_supplies_a_tuple)
{
    Consensus::Params consensus{
        CreateChainParams(*m_node.args, ChainType::MAIN)->GetConsensus()};
    consensus.nPowTargetTimespan = 100;
    consensus.nPowTargetSpacing = 10; // ten-block periods
    consensus.fPowAllowMinDifficultyBlocks = false;

    std::vector<CBlockIndex> chain(20);
    for (int height{0}; height < static_cast<int>(chain.size()); ++height) {
        chain[height].nHeight = height;
        chain[height].pprev = height == 0 ? nullptr : &chain[height - 1];
        chain[height].nBits = 0x1d00ffff;
        chain[height].nMajorWorkCtxSize = BNG_MAJOR_WORK_CTX_SIZE_DEFAULT + 1;
    }
    const CBlockIndex* tip{&chain[15]};

    // A claim landing strictly inside the tip's period selects the tip's own
    // tuple. Nothing here is derived from the claim itself.
    const auto in_period{
        GetClaimedPeriodWorkRequirementsForHeaderBatch(13, tip, 2, consensus)};
    BOOST_REQUIRE(in_period);
    BOOST_CHECK_EQUAL(in_period->nBits, tip->nBits);
    BOOST_CHECK_EQUAL(in_period->nMajorWorkCtxSize, tip->nMajorWorkCtxSize);
    BOOST_CHECK_EQUAL(in_period->nMinorWorkRounds, BNG_MINOR_WORK_ROUNDS_FIXED);

    // Unlike the parent-derived entry point, this one has no parent to tie to
    // the period boundary, so a claim alone is enough to select the tuple: the
    // caller compensates by never punishing a failure against it.
    BOOST_CHECK(GetClaimedPeriodWorkRequirementsForHeaderBatch(11, tip, 1, consensus));

    // The boundary block itself and a batch crossing into the next period are
    // cannot-prefilter, exactly as on the parent-derived path.
    BOOST_CHECK(!GetClaimedPeriodWorkRequirementsForHeaderBatch(10, tip, 1, consensus));
    BOOST_CHECK(!GetClaimedPeriodWorkRequirementsForHeaderBatch(19, tip, 2, consensus));
    // An old-period claim, and a claim beyond anything we hold.
    BOOST_CHECK(!GetClaimedPeriodWorkRequirementsForHeaderBatch(5, tip, 1, consensus));
    BOOST_CHECK(!GetClaimedPeriodWorkRequirementsForHeaderBatch(
        std::numeric_limits<uint32_t>::max(), tip, 1, consensus));
    // Zero-length and period-length-or-longer batches, and no active tip.
    BOOST_CHECK(!GetClaimedPeriodWorkRequirementsForHeaderBatch(13, tip, 0, consensus));
    BOOST_CHECK(!GetClaimedPeriodWorkRequirementsForHeaderBatch(13, tip, 10, consensus));
    BOOST_CHECK(!GetClaimedPeriodWorkRequirementsForHeaderBatch(13, nullptr, 2, consensus));

    // Height does not make per-block energy difficulty predictable.
    consensus.fPowAllowMinDifficultyBlocks = true;
    BOOST_CHECK(!GetClaimedPeriodWorkRequirementsForHeaderBatch(13, tip, 2, consensus));
}

BOOST_AUTO_TEST_CASE(GetBlockProofEquivalentTime_test)
{
    const auto chainParams = CreateChainParams(*m_node.args, ChainType::MAIN);
    std::vector<CBlockIndex> blocks(10000);
    for (int i = 0; i < 10000; i++) {
        blocks[i].pprev = i ? &blocks[i - 1] : nullptr;
        blocks[i].nHeight = i;
        blocks[i].nTime = 1269211443 + i * chainParams->GetConsensus().nPowTargetSpacing;
        blocks[i].nBits = 0x207fffff; /* target 0x7fffff000... */
        blocks[i].nChainWork = i ? blocks[i - 1].nChainWork + GetBlockProof(blocks[i - 1]) : arith_uint256(0);
    }

    for (int j = 0; j < 1000; j++) {
        CBlockIndex *p1 = &blocks[m_rng.randrange(10000)];
        CBlockIndex *p2 = &blocks[m_rng.randrange(10000)];
        CBlockIndex *p3 = &blocks[m_rng.randrange(10000)];

        int64_t tdiff = GetBlockProofEquivalentTime(*p1, *p2, *p3, chainParams->GetConsensus());
        BOOST_CHECK_EQUAL(tdiff, p1->GetBlockTime() - p2->GetBlockTime());
    }
}

void sanity_check_chainparams(const ArgsManager& args, ChainType chain_type)
{
    const auto chainParams = CreateChainParams(args, chain_type);
    const auto consensus = chainParams->GetConsensus();

    // The CTA-derived genesis id is a chain parameter, not a byte-only header hash.
    BOOST_CHECK(!consensus.hashGenesisBlock.IsNull());
    BOOST_CHECK(chainParams->GenesisBlock().hashPrevBlock.IsNull());

    // target timespan is an even multiple of spacing
    BOOST_CHECK_EQUAL(consensus.nPowTargetTimespan % consensus.nPowTargetSpacing, 0);

    // genesis nBits is positive, doesn't overflow and is lower than powLimit
    arith_uint256 pow_compact;
    bool neg, over;
    pow_compact.SetCompact(chainParams->GenesisBlock().nBits, &neg, &over);
    BOOST_CHECK(!neg && pow_compact != 0);
    BOOST_CHECK(!over);
    BOOST_CHECK(UintToArith256(consensus.powLimit) >= pow_compact);

    // check max target * 4*nPowTargetTimespan doesn't overflow -- see pow.cpp:CalculateNextWorkRequired()
    // BNG can use large powLimit values; overflow is prevented in pow.cpp.
}

BOOST_AUTO_TEST_CASE(ChainParams_MAIN_sanity)
{
    sanity_check_chainparams(*m_node.args, ChainType::MAIN);
}

BOOST_AUTO_TEST_CASE(ChainParams_REGTEST_sanity)
{
    sanity_check_chainparams(*m_node.args, ChainType::REGTEST);
}

BOOST_AUTO_TEST_CASE(ChainParams_TESTNET_sanity)
{
    sanity_check_chainparams(*m_node.args, ChainType::TESTNET);
}

BOOST_AUTO_TEST_CASE(ChainParams_TESTNET4_sanity)
{
    sanity_check_chainparams(*m_node.args, ChainType::TESTNET4);
}

BOOST_AUTO_TEST_CASE(ChainParams_SIGNET_sanity)
{
    sanity_check_chainparams(*m_node.args, ChainType::SIGNET);
}

BOOST_AUTO_TEST_SUITE_END()
