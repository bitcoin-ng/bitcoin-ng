// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chainparams.h>
#include <common/args.h>
#include <crypto/ctam_client.h>
#include <crypto/ctam_mining.h>
#include <node/ctam_miner.h>
#include <node/ctam_sync.h>
#include <primitives/block.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <univalue.h>

#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <cstdint>
#include <string>

namespace {

constexpr int DEFAULT_CTAM_TIMEOUT_MS{5000};

CTAMClientOptions GetCTAMClientOptions()
{
    return {
        .base_url = gArgs.GetArg("-ctamresturl", "http://127.0.0.1:8080/"),
        .timeout_ms = static_cast<int>(gArgs.GetIntArg("-ctamtimeoutms", DEFAULT_CTAM_TIMEOUT_MS)),
    };
}

//! The first block on regtest's genesis, with the nonce left for the server to find.
CBlockHeader ChildOfGenesis()
{
    const CBlock& genesis{Params().GenesisBlock()};
    CBlockHeader header;
    header.nVersion = 4;
    header.hashPrevBlock = Params().GetConsensus().hashGenesisBlock;
    header.hashMerkleRoot = uint256::ONE;
    header.nTime = genesis.nTime + 600;
    header.nBits = genesis.nBits;
    header.nMajorWorkCtxSize = genesis.nMajorWorkCtxSize;
    header.nMinorWorkRounds = genesis.nMinorWorkRounds;
    header.nHeight = 1;
    header.nNonce = 0;
    return header;
}

} // namespace

//! Smoke tests of the seven routes against the CTAM server the suite runs with,
//! a regtest server without a data directory.
BOOST_FIXTURE_TEST_SUITE(ctam_rest_client_tests, RegTestingSetup)

BOOST_AUTO_TEST_CASE(info_is_this_networks_server)
{
    CtamRestClient client{GetCTAMClientOptions()};
    BOOST_CHECK_EQUAL(client.Health()["status"].get_str(), "ok");

    const auto info{client.Info()};
    BOOST_CHECK(node::CheckCtamNetworkIdentity(info, Params().GetConsensus()));
    BOOST_CHECK(node::CheckCtamGenesis(info, Params().GetConsensus()));
    BOOST_CHECK_EQUAL(info.initial_context_size, BNG_MAJOR_WORK_CTX_SIZE_DEFAULT);
    BOOST_CHECK_EQUAL(info.seed_blob_sha256, Params().GetConsensus().ctam_resize_seed_blob_sha256);
    BOOST_CHECK_EQUAL(info.epoch_blocks, 1008U);
    BOOST_CHECK_EQUAL(info.big_period_blocks, 144U);
}

BOOST_AUTO_TEST_CASE(mine_connect_and_look_up_a_block)
{
    CtamRestClient client{GetCTAMClientOptions()};
    client.AdminReset();

    const CBlockHeader header{ChildOfGenesis()};
    const auto mined{client.Mine(SerializeCtamHeader(header), 0, 255)};
    BOOST_REQUIRE(mined.found);
    BOOST_CHECK(node::DigestMeetsTarget(mined.digest, header.nBits));
    CBlockHeader solved{header};
    solved.nNonce = mined.nonce;
    BOOST_CHECK(mined.header == SerializeCtamHeader(solved));

    // Mining stores nothing; connecting does, under the digest.
    BOOST_CHECK(!client.Context(uint256{mined.digest}.ToString()));
    const auto connected{client.Connect(mined.header)};
    BOOST_CHECK(connected.digest == mined.digest);
    BOOST_CHECK_EQUAL(connected.hash, uint256{mined.digest}.ToString());
    BOOST_CHECK_EQUAL(connected.height, 1U);

    const auto context{client.Context(connected.hash)};
    BOOST_REQUIRE(context);
    BOOST_CHECK_EQUAL(context->height, 1U);
    BOOST_CHECK_EQUAL(context->e, 0U);
    BOOST_CHECK_EQUAL(context->k, 0U);
    BOOST_CHECK_EQUAL(context->l, 1U);

    const auto blocks{client.Blocks()};
    BOOST_CHECK_EQUAL(blocks.blocks, 2U);
    BOOST_CHECK(std::ranges::any_of(blocks.tips, [&](const auto& tip) { return tip.hash == connected.hash && tip.height == 1; }));

    // A second connect is refused, and the refusal names the block.
    try {
        client.Connect(mined.header);
        BOOST_ERROR("a second connect was accepted");
    } catch (const CtamRestError& e) {
        BOOST_CHECK(e.IsProblem("already-connected"));
        BOOST_CHECK_EQUAL(e.BlockHash().value_or(""), connected.hash);
    }
}

BOOST_AUTO_TEST_CASE(refusals_carry_their_code)
{
    CtamRestClient client{GetCTAMClientOptions()};
    client.AdminReset();

    CBlockHeader orphan{ChildOfGenesis()};
    orphan.hashPrevBlock = uint256::ONE;
    try {
        client.Connect(SerializeCtamHeader(orphan));
        BOOST_ERROR("a header without a connected parent was accepted");
    } catch (const CtamRestError& e) {
        BOOST_CHECK(e.IsProblem("parent-not-connected"));
        BOOST_CHECK_EQUAL(e.HttpStatus(), 404);
    }

    CBlockHeader wrong_height{ChildOfGenesis()};
    wrong_height.nHeight = 7;
    try {
        client.Connect(SerializeCtamHeader(wrong_height));
        BOOST_ERROR("a header at the wrong height was accepted");
    } catch (const CtamRestError& e) {
        BOOST_CHECK(e.IsProblem("bad-height"));
        BOOST_CHECK_EQUAL(e.HttpStatus(), 409);
    }

    BOOST_CHECK(!client.Context(std::string(64, '1')));
}

BOOST_AUTO_TEST_SUITE_END()
