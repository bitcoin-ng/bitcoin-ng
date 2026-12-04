// Copyright (c) 2009-present The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chainparams.h>
#include <chain.h>
#include <common/args.h>
#include <consensus/consensus.h>
#include <test/util/setup_common.h>
#include <util/chaintype.h>
#include <util/time.h>

#include <boost/test/unit_test.hpp>

#include <stdexcept>
#include <string>

BOOST_AUTO_TEST_SUITE(bng_regtest_init_tests)

// Treat chainparams as a black box: assert what regtest params *are*,
// then bootstrap the heavyweight fixture that tends to break first.
BOOST_AUTO_TEST_CASE(testchain100setup_regtest_bootstrap_smoke)
{
    SelectParams(ChainType::REGTEST);
    const CChainParams& params = Params();

    // GIP-0001 identity assertions (black box expectations).
    const auto msg = params.MessageStart();
    BOOST_REQUIRE_EQUAL(msg[0], 0x42);
    BOOST_REQUIRE_EQUAL(msg[1], 0x4e);
    BOOST_REQUIRE_EQUAL(msg[2], 0x47);
    BOOST_REQUIRE_EQUAL(msg[3], 0x03);
    BOOST_REQUIRE_EQUAL(params.GetDefaultPort(), 19444);
    BOOST_REQUIRE_EQUAL(params.Bech32HRP(), "bngr");

    // Common cause: genesis timestamp too far in the future for header time checks.
    const int64_t now = GetTime();
    const int64_t genesis_time = static_cast<int64_t>(params.GenesisBlock().nTime);
    BOOST_REQUIRE_MESSAGE(
        genesis_time <= now + MAX_FUTURE_BLOCK_TIME,
        "regtest genesis nTime is too far in the future for chain init.\n"
        "genesis.nTime=" << genesis_time << " now=" << now
                         << " max_future=" << (now + MAX_FUTURE_BLOCK_TIME));

    // The “break surface”: full chainstate init + genesis handling.
    try {
        TestChain100Setup setup{ChainType::REGTEST};
        (void)setup;
        BOOST_CHECK(true);
    } catch (const std::exception& e) {
        BOOST_FAIL(std::string{
            "TestChain100Setup(regtest) threw. This fixture does full chainstate init "
            "(including genesis acceptance), so it will fail on genesis/consensus/init issues.\n"
            "Exception: "} + e.what());
    }
}

namespace {
std::unique_ptr<const CChainParams> ParamsWithTestOption(ChainType chain, const std::string& option)
{
    ArgsManager args;
    args.ForceSetArg("-test", option);
    return CreateChainParams(args, chain);
}
} // namespace

//! Regtest's epoch is 1008 blocks unless -test=epochblocks sets it, and the
//! adjustment week is the epoch's target timespan.
BOOST_AUTO_TEST_CASE(regtest_epochblocks_sets_the_epoch)
{
    const auto standard{CreateChainParams(ArgsManager{}, ChainType::REGTEST)};
    BOOST_CHECK_EQUAL(standard->GetConsensus().DifficultyAdjustmentInterval(), 1008);
    BOOST_CHECK_EQUAL(standard->GetConsensus().nPowTargetTimespan, 7 * 24 * 60 * 60);
    BOOST_CHECK_EQUAL(standard->GetConsensus().dual_pow_week_seconds, 7 * 24 * 60 * 60);

    for (const int blocks : {12, 24, 1008}) {
        const auto params{ParamsWithTestOption(ChainType::REGTEST, "epochblocks=" + std::to_string(blocks))};
        const auto& consensus{params->GetConsensus()};
        BOOST_CHECK_EQUAL(consensus.nPowTargetSpacing, 600);
        BOOST_CHECK_EQUAL(consensus.DifficultyAdjustmentInterval(), blocks);
        BOOST_CHECK_EQUAL(consensus.nPowTargetTimespan, int64_t{blocks} * 600);
        BOOST_CHECK_EQUAL(consensus.dual_pow_week_seconds, int64_t{blocks} * 600);
    }
}

//! Below 12 blocks the boundary parent's median-time-past window leaves the
//! epoch; above 1008 is longer than any network's. Neither is accepted, and
//! neither is anything that is not a number.
BOOST_AUTO_TEST_CASE(regtest_epochblocks_refuses_out_of_range)
{
    for (const std::string value : {"11", "6", "0", "-24", "1009", "", "24x", "two"}) {
        BOOST_CHECK_THROW(ParamsWithTestOption(ChainType::REGTEST, "epochblocks=" + value), std::runtime_error);
    }
}

//! The option is read for regtest only; every other network keeps 1008.
BOOST_AUTO_TEST_CASE(epochblocks_leaves_other_networks_alone)
{
    for (const ChainType chain : {ChainType::MAIN, ChainType::TESTNET, ChainType::TESTNET4, ChainType::SIGNET}) {
        const auto params{ParamsWithTestOption(chain, "epochblocks=24")};
        BOOST_CHECK_EQUAL(params->GetConsensus().DifficultyAdjustmentInterval(), 1008);
        BOOST_CHECK_EQUAL(params->GetConsensus().dual_pow_week_seconds, 7 * 24 * 60 * 60);
    }
}

BOOST_AUTO_TEST_SUITE_END()
