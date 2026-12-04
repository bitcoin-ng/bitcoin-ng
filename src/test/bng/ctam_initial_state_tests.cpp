// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chainparams.h>
#include <common/args.h>
#include <consensus/params.h>
#include <crypto/ctam_client.h>
#include <crypto/ctam_trunk_identity.h>
#include <crypto/sha256.h>
#include <node/ctam_sync.h>
#include <primitives/block.h>
#include <test/util/setup_common.h>
#include <util/chaintype.h>

#include <boost/test/unit_test.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

/**
 * The handshake: is the CTAM server on this network, and does it derive this
 * network's genesis?
 *
 * `network_s0_hash` is a per-network constant that nothing the chain does
 * moves. `node::CheckCtamNetworkIdentity()` compares it against S0 derived from
 * `chainparams` alone, which is what makes it an identity: nothing in the local
 * derivation is read from the server.
 *
 * **Path A** is `IndependentS0()` below: this test's own implementation of the
 * identity encoding, written from the contract rather than by calling the
 * production helper. It assembles the preimage byte by byte and doubles the tag
 * digest by hand, so it shares no code with Path B and cannot inherit a bug
 * from it.
 *
 * **Path B** is the production code, fed synthesized `GET /info` answers so
 * every branch is reachable without a server.
 *
 * The cross-repo fixed vectors, hex handling and per-chain pins live in
 * ctam_trunk_identity_tests.cpp; this file does not repeat them.
 */

BOOST_FIXTURE_TEST_SUITE(ctam_initial_state_tests, BasicTestingSetup)

namespace {
//! The blob every BNG network is pinned to (the shipped `minrndseed.blob`).
const char* const BNG_BLOB{"b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1"};
//! Any valid 32-byte digest that is not the pinned one. A server started
//! against a different seed file reports something like this.
const char* const FOREIGN_BLOB{"1111111111111111111111111111111111111111111111111111111111111111"};

CtamTrunkHash Blob(std::string_view hex)
{
    const auto parsed{CtamTrunkHashFromHex(hex)};
    BOOST_REQUIRE(parsed.has_value());
    return *parsed;
}

/**
 * Path A: S0 built from the encoding contract, sharing nothing with Path B.
 *
 *   TaggedHash(tag, floor_context_size:u64le || blob[32] || init_b0_with_random_blob_seed:u8)
 *   TaggedHash(tag, msg) = SHA256(SHA256(tag) || SHA256(tag) || msg)
 *
 * The size is a parameter here even though production pins it, so this can be
 * used to build the "server at a *different* floor" case below -- a server that
 * would be on another network. The little-endian width is written as an explicit
 * byte loop rather than a memcpy of a uint64_t, because the contract fixes the
 * preimage at 8 bytes regardless of the local field type. A memcpy would agree
 * with the production code on a little-endian host for the wrong reason and
 * disagree with CTAM on a big-endian one.
 */
CtamTrunkHash IndependentS0(std::string_view tag, uint64_t context_size,
                            const CtamTrunkHash& blob, bool init_b0_with_random_blob_seed)
{
    unsigned char tag_digest[CSHA256::OUTPUT_SIZE];
    CSHA256()
        .Write(reinterpret_cast<const unsigned char*>(tag.data()), tag.size())
        .Finalize(tag_digest);

    std::vector<unsigned char> msg;
    msg.reserve(8 + 32 + 1);
    for (int i{0}; i < 8; ++i) {
        msg.push_back(static_cast<unsigned char>((context_size >> (8 * i)) & 0xff));
    }
    msg.insert(msg.end(), blob.begin(), blob.end());
    msg.push_back(init_b0_with_random_blob_seed ? 1 : 0);

    CtamTrunkHash out{};
    CSHA256()
        .Write(tag_digest, sizeof(tag_digest))
        .Write(tag_digest, sizeof(tag_digest))
        .Write(msg.data(), msg.size())
        .Finalize(out.data());
    return out;
}

/**
 * A `GET /info` answer from a server on the network described by
 * (tag, blob, fill), with this network's genesis.
 *
 * `network_s0_hash` comes from Path A, so the network-identity assertions below
 * meet the production code through an independently derived value rather than
 * through `ComputeCtamS0` compared against itself.
 */
CtamRestClient::InfoResult InfoOfNetwork(std::string_view tag,
                                         std::string_view blob_hex,
                                         bool init_b0_with_random_blob_seed)
{
    return CtamRestClient::InfoResult{
        .ctam_version = "1.0.0",
        .network_s0_hash = IndependentS0(tag, CTAM_S0_FLOOR_CONTEXT_SIZE, Blob(blob_hex), init_b0_with_random_blob_seed),
        .seed_blob_sha256 = std::string{blob_hex},
        .initial_context_size = CTAM_S0_FLOOR_CONTEXT_SIZE,
        .genesis = Params().GetConsensus().hashGenesisBlock.ToString(),
        .epoch_blocks = 1008,
        .big_period_blocks = 144,
        .blocks = 1,
        .branches = 1,
    };
}

//! This network's own pins, read from chainparams rather than restated here, so
//! a change to the network's CTAM identity reaches these tests.
CtamRestClient::InfoResult InfoOfThisNetwork(const Consensus::Params& consensus)
{
    return InfoOfNetwork(consensus.ctam_trunk_s0_tag,
                         consensus.ctam_resize_seed_blob_sha256,
                         consensus.ctam_init_b0_with_random_blob_seed);
}
} // namespace

// ---------------------------------------------------------------------------
// Which network is this server on?
// ---------------------------------------------------------------------------

/**
 * Path A and Path B agree on this network's identity.
 *
 * The handshake's central assertion, without the server: what regtest's
 * configuration says its `network_s0_hash` must be, computed twice by code that
 * shares nothing.
 */
BOOST_AUTO_TEST_CASE(handshake_accepts_this_networks_server)
{
    const auto& consensus{Params().GetConsensus()};
    const auto info{InfoOfThisNetwork(consensus)};

    BOOST_CHECK(node::CheckCtamNetworkIdentity(info, consensus));
    // Anchored to the constant, not merely to the other path: this is the value
    // a live server reports and the Python side pins.
    BOOST_CHECK_EQUAL(CtamTrunkHashToHex(info.network_s0_hash),
                      "d0b3eb3254f24b7f2854fe9c63614f8bf08009f825f48ab7c5462f9f36034ac7");
}

/**
 * A server seeded from a different blob is refused.
 *
 * This is the divergence the identity exists for. Such a server is entirely
 * self-consistent -- its `trunk_hash` equals its own `network_s0_hash`, so it
 * reports a perfectly good initial state -- while deriving different block ids
 * from the same headers. Only a comparison against `chainparams` sees it, which
 * is why the local derivation reads nothing from the response.
 */
BOOST_AUTO_TEST_CASE(handshake_rejects_a_foreign_seed_blob)
{
    const auto& consensus{Params().GetConsensus()};
    const auto info{InfoOfNetwork(consensus.ctam_trunk_s0_tag, FOREIGN_BLOB,
                                    consensus.ctam_init_b0_with_random_blob_seed)};

    BOOST_CHECK(!node::CheckCtamNetworkIdentity(info, consensus));
}

/**
 * A server whose B_0 is zeros where this network's is the blob is refused.
 *
 * Same blob, opposite flag, materially different B_0 -- which is why the flag
 * is in the preimage: without it the two would compute an identical value.
 */
BOOST_AUTO_TEST_CASE(handshake_rejects_a_flipped_seeding_flag)
{
    const auto& consensus{Params().GetConsensus()};
    const auto info{InfoOfNetwork(consensus.ctam_trunk_s0_tag,
                                    consensus.ctam_resize_seed_blob_sha256,
                                    !consensus.ctam_init_b0_with_random_blob_seed)};

    BOOST_CHECK(!node::CheckCtamNetworkIdentity(info, consensus));
}

//! A future encoding bump (`/1` -> `/2`) must not silently agree with the old
//! one. That is the whole reason the tag carries a version and lives in
//! chainparams rather than in a header constant.
BOOST_AUTO_TEST_CASE(handshake_rejects_a_foreign_domain_tag)
{
    const auto& consensus{Params().GetConsensus()};
    const auto info{InfoOfNetwork("BNG/CTAM/TrunkS0/2",
                                    consensus.ctam_resize_seed_blob_sha256,
                                    consensus.ctam_init_b0_with_random_blob_seed)};

    BOOST_CHECK(!node::CheckCtamNetworkIdentity(info, consensus));
}

/**
 * A server whose S0 was taken at a different floor is refused.
 *
 * Not reachable by configuration -- the floor is a constant on both sides -- but
 * it is the case that would silently pass if someone put the live `context_size`
 * into the preimage. The assertion costs nothing and pins the intent.
 */
BOOST_AUTO_TEST_CASE(handshake_rejects_a_different_floor_context_size)
{
    const auto& consensus{Params().GetConsensus()};
    auto info{InfoOfThisNetwork(consensus)};

    info.network_s0_hash = IndependentS0(consensus.ctam_trunk_s0_tag,
                                           CTAM_S0_FLOOR_CONTEXT_SIZE + 1,
                                           Blob(consensus.ctam_resize_seed_blob_sha256),
                                           consensus.ctam_init_b0_with_random_blob_seed);
    BOOST_CHECK(!node::CheckCtamNetworkIdentity(info, consensus));
}

//! The server derives genesis from B_0; the node checks it against its own
//! hashGenesisBlock in the same handshake.
BOOST_AUTO_TEST_CASE(handshake_checks_the_servers_genesis)
{
    const auto& consensus{Params().GetConsensus()};
    auto info{InfoOfThisNetwork(consensus)};
    BOOST_CHECK(node::CheckCtamGenesis(info, consensus));
    info.genesis = std::string(64, 'a');
    BOOST_CHECK(!node::CheckCtamGenesis(info, consensus));
}

//! A network that pins no CTAM identity has nothing to compare against, and the
//! opt-out is documented on Consensus::Params. Every shipped chain does pin one
//! (ctam_trunk_identity_tests.cpp asserts that), so this covers the escape hatch
//! rather than any current network.
BOOST_AUTO_TEST_CASE(handshake_is_vacuous_without_a_pinned_blob)
{
    const auto& consensus{Params().GetConsensus()};
    Consensus::Params unpinned{consensus};
    unpinned.ctam_resize_seed_blob_sha256.clear();

    BOOST_CHECK(node::CheckCtamNetworkIdentity(InfoOfNetwork(consensus.ctam_trunk_s0_tag,
                                                             FOREIGN_BLOB,
                                                             consensus.ctam_init_b0_with_random_blob_seed),
                                               unpinned));
}

//! The mismatch message names the four inputs, because one hash comparison
//! cannot say which of them differs and the operator's next step is to edit a
//! config file.
BOOST_AUTO_TEST_CASE(mismatch_message_names_the_inputs)
{
    const auto& consensus{Params().GetConsensus()};
    const auto info{InfoOfNetwork(consensus.ctam_trunk_s0_tag, FOREIGN_BLOB,
                                    !consensus.ctam_init_b0_with_random_blob_seed)};
    const std::string message{node::CtamNetworkIdentityMismatchMessage(info, consensus)};

    BOOST_CHECK(message.find(CtamTrunkHashToHex(info.network_s0_hash)) != std::string::npos);
    BOOST_CHECK(message.find(consensus.ctam_trunk_s0_tag) != std::string::npos);
    BOOST_CHECK(message.find(consensus.ctam_resize_seed_blob_sha256) != std::string::npos);
    BOOST_CHECK(message.find(FOREIGN_BLOB) != std::string::npos);
    BOOST_CHECK(message.find("init_b0_with_random_blob_seed") != std::string::npos);
}

//! The server's epoch must be the node's retarget interval, on every network:
//! the server accepts a width change only where its own epoch closes.
BOOST_AUTO_TEST_CASE(handshake_checks_the_servers_epoch_on_every_network)
{
    for (const ChainType chain : {ChainType::MAIN, ChainType::TESTNET, ChainType::TESTNET4, ChainType::SIGNET, ChainType::REGTEST}) {
        const auto params{CreateChainParams(ArgsManager{}, chain)};
        const auto& consensus{params->GetConsensus()};
        auto info{InfoOfThisNetwork(consensus)};
        info.epoch_blocks = 1008;
        BOOST_CHECK(node::CheckCtamEpoch(info, consensus));
        for (const uint64_t other : {24U, 1007U, 1009U, 0U}) {
            info.epoch_blocks = other;
            BOOST_CHECK(!node::CheckCtamEpoch(info, consensus));
        }
    }
}

//! A regtest node with -test=epochblocks=24 accepts a server on a 24-block
//! epoch and refuses one on 1008, and the refusal names both lengths.
BOOST_AUTO_TEST_CASE(handshake_checks_a_short_regtest_epoch)
{
    ArgsManager args;
    args.ForceSetArg("-test", "epochblocks=24");
    const auto params{CreateChainParams(args, ChainType::REGTEST)};
    const auto& consensus{params->GetConsensus()};
    auto info{InfoOfThisNetwork(consensus)};

    info.epoch_blocks = 24;
    BOOST_CHECK(node::CheckCtamEpoch(info, consensus));

    info.epoch_blocks = 1008;
    BOOST_CHECK(!node::CheckCtamEpoch(info, consensus));
    const std::string message{node::CtamEpochMismatchMessage(info, consensus)};
    BOOST_CHECK(message.find("epoch is 1008 blocks") != std::string::npos);
    BOOST_CHECK(message.find("retarget interval is 24 blocks") != std::string::npos);
    BOOST_CHECK(message.find("--epoch 24") != std::string::npos);
}

BOOST_AUTO_TEST_SUITE_END()
