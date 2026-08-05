// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chainparams.h>
#include <consensus/params.h>
#include <crypto/ctam_client.h>
#include <crypto/ctam_trunk_identity.h>
#include <primitives/block.h>
#include <test/util/setup_common.h>

#include <boost/test/unit_test.hpp>

#include <cstdint>
#include <string>
#include <vector>

BOOST_FIXTURE_TEST_SUITE(ctam_trunk_identity_tests, BasicTestingSetup)

namespace {
CtamTrunkHash Blob(std::string_view hex)
{
    const auto parsed{CtamTrunkHashFromHex(hex)};
    BOOST_REQUIRE(parsed.has_value());
    return *parsed;
}

const CtamTrunkHash ZERO_BLOB{Blob(std::string(64, '0'))};

//! The blob every BNG network is pinned to, and the digest of the shipped
//! `minrndseed.blob`.
const char* const BNG_BLOB{"b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1"};
} // namespace

/**
 * Cross-repo fixed vectors, from `ctam/src/state/identity.rs::fixed_vectors`.
 *
 * These are the whole point of the module. Every other test here can pass while
 * BNG and CTAM compute different values for the same state -- these are the ones
 * that cannot. A failure means the encoding has drifted and is a protocol
 * change, not a bug to paper over: if the encoding is intended to change, the
 * tag version bumps (`/1` -> `/2`) on both sides together.
 *
 * CTAM states these at context size 27, which is the floor ComputeCtamS0 pins,
 * so they are reproduced here with no size argument to pass.
 */
BOOST_AUTO_TEST_CASE(s0_matches_ctam_fixed_vectors)
{
    BOOST_CHECK_EQUAL(
        CtamTrunkHashToHex(ComputeCtamS0(CTAM_TRUNK_S0_TAG_V1, ZERO_BLOB, /*seed_empty_trunk=*/false)),
        "6b0b2e812900329e7d5b3dc7f6549e23df9562584044e46b6210763662f3145c");
    BOOST_CHECK_EQUAL(
        CtamTrunkHashToHex(ComputeCtamS0(CTAM_TRUNK_S0_TAG_V1, ZERO_BLOB, /*seed_empty_trunk=*/true)),
        "4454e501b10b6e7e0d9b342ea6deea4da13bdf708267c8b6e25e672411fe4e7f");
}

/**
 * The two real network identities, from the same CTAM fixed-vector block.
 *
 * These are the values a correctly configured server publishes as
 * `network_s0_hash`, for the shipped `minrndseed.blob` under either setting of
 * `always_preseed_random_state`. The functional harness starts CTAM with **no
 * config file**, where the server's own default is `false`, so the first is what
 * a BNG node expects; the shipped `config.toml` sets it `true`, which is a
 * plausible one-line misconfiguration and now produces a startup error rather
 * than silently different block ids.
 */
BOOST_AUTO_TEST_CASE(s0_matches_the_shipped_blob_network_identities)
{
    BOOST_CHECK_EQUAL(
        CtamTrunkHashToHex(ComputeCtamS0(CTAM_TRUNK_S0_TAG_V1, Blob(BNG_BLOB), /*seed_empty_trunk=*/false)),
        "c5a1b4c390b9a2a4ea261c1f77e236fea035c7cb5ac5cd57323891fb84dc0ad9");
    BOOST_CHECK_EQUAL(
        CtamTrunkHashToHex(ComputeCtamS0(CTAM_TRUNK_S0_TAG_V1, Blob(BNG_BLOB), /*seed_empty_trunk=*/true)),
        "d0b3eb3254f24b7f2854fe9c63614f8bf08009f825f48ab7c5462f9f36034ac7");
}

/**
 * Discrimination: every input must change the output.
 *
 * `seed_empty_trunk` is the one that bites. It selects whether a fresh trunk is
 * blob-filled or zeroed, so two nodes differing only in it hold materially
 * different initial trunks while deriving different block ids. This is the test
 * that fails if someone later decides the flag is redundant.
 *
 * The context size is **not** on this list, and that is deliberate: it is pinned
 * at the floor inside ComputeCtamS0, because a value that moved with difficulty
 * retargeting could not identify a network. The pinning itself is asserted
 * below.
 */
BOOST_AUTO_TEST_CASE(every_s0_input_is_covered)
{
    const auto base{ComputeCtamS0(CTAM_TRUNK_S0_TAG_V1, Blob(BNG_BLOB), false)};

    BOOST_CHECK(ComputeCtamS0(CTAM_TRUNK_S0_TAG_V1, ZERO_BLOB, false) != base);
    BOOST_CHECK(ComputeCtamS0(CTAM_TRUNK_S0_TAG_V1, Blob(BNG_BLOB), true) != base);
    BOOST_CHECK(ComputeCtamS0("BNG/CTAM/TrunkS0/2", Blob(BNG_BLOB), false) != base);
}

/**
 * The floor is what goes into the preimage, and it is the floor of record.
 *
 * Written as a byte-level reconstruction rather than a call-with-27, because
 * the failure this guards against is exactly a future edit that starts feeding
 * a live `context_size` in: such an edit still passes every equality above,
 * since those never name a size. Here it cannot.
 */
BOOST_AUTO_TEST_CASE(s0_is_pinned_at_the_floor_context_size)
{
    BOOST_CHECK_EQUAL(CTAM_S0_FLOOR_CONTEXT_SIZE, CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE);
    // Genesis is mined at the floor on every network, which is why the reset
    // origin the node cares about coincides with the network identity.
    BOOST_CHECK_EQUAL(CTAM_S0_FLOOR_CONTEXT_SIZE, BNG_MAJOR_WORK_CTX_SIZE_DEFAULT);

    const auto blob{Blob(BNG_BLOB)};
    std::vector<unsigned char> msg;
    for (int i{0}; i < 8; ++i) {
        msg.push_back(static_cast<unsigned char>((uint64_t{CTAM_S0_FLOOR_CONTEXT_SIZE} >> (8 * i)) & 0xff));
    }
    msg.insert(msg.end(), blob.begin(), blob.end());
    msg.push_back(0);

    BOOST_CHECK(CtamTaggedHash(CTAM_TRUNK_S0_TAG_V1, msg) ==
                ComputeCtamS0(CTAM_TRUNK_S0_TAG_V1, blob, false));
}

//! BIP-340 construction, spelled out rather than trusted.
BOOST_AUTO_TEST_CASE(tagged_hash_is_bip340)
{
    const std::string tag{"BNG/CTAM/TrunkS0/1"};
    const std::vector<unsigned char> msg{'p', 'a', 'y', 'l', 'o', 'a', 'd'};

    CtamTrunkHash tag_hash{};
    CSHA256().Write(reinterpret_cast<const unsigned char*>(tag.data()), tag.size()).Finalize(tag_hash.data());
    CtamTrunkHash expected{};
    CSHA256()
        .Write(tag_hash.data(), tag_hash.size())
        .Write(tag_hash.data(), tag_hash.size())
        .Write(msg.data(), msg.size())
        .Finalize(expected.data());

    BOOST_CHECK(CtamTaggedHash(tag, msg) == expected);
}

/**
 * Hex is plain first-byte-first, **not** uint256's reversed display order.
 *
 * This is the trap the type exists to prevent: a reversed S0 fails to compare
 * equal with nothing in the error to say why. Pinned with an asymmetric value
 * so a reversal cannot pass.
 */
BOOST_AUTO_TEST_CASE(hex_is_not_reversed)
{
    const std::string hex{"0102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20"};
    const auto parsed{CtamTrunkHashFromHex(hex)};
    BOOST_REQUIRE(parsed.has_value());
    BOOST_CHECK_EQUAL((*parsed)[0], 0x01);
    BOOST_CHECK_EQUAL((*parsed)[31], 0x20);
    BOOST_CHECK_EQUAL(CtamTrunkHashToHex(*parsed), hex);
}

BOOST_AUTO_TEST_CASE(hex_parsing_rejects_malformed_input)
{
    BOOST_CHECK(!CtamTrunkHashFromHex("").has_value());
    BOOST_CHECK(!CtamTrunkHashFromHex(std::string(63, 'a')).has_value());
    BOOST_CHECK(!CtamTrunkHashFromHex(std::string(65, 'a')).has_value());
    BOOST_CHECK(!CtamTrunkHashFromHex(std::string(64, 'g')).has_value());
    // Uppercase is accepted on read -- CTAM's own from_hex accepts either case
    // -- but always normalises to lowercase bytes.
    const auto upper{CtamTrunkHashFromHex(std::string(64, 'A'))};
    BOOST_REQUIRE(upper.has_value());
    BOOST_CHECK_EQUAL(CtamTrunkHashToHex(*upper), std::string(64, 'a'));
}

/**
 * Every network pins a CTAM identity, and they must be internally consistent.
 *
 * A network whose pinned digest is unparseable would make ComputeCtamS0
 * unreachable at exactly the sites that matter, and the failure would surface
 * as a startup error rather than as a bad constant.
 */
BOOST_AUTO_TEST_CASE(every_chain_pins_a_usable_ctam_identity)
{
    for (const auto& chain : {ChainType::MAIN, ChainType::TESTNET, ChainType::TESTNET4,
                              ChainType::SIGNET, ChainType::REGTEST}) {
        const auto params{CreateChainParams(*m_node.args, chain)};
        const auto& consensus{params->GetConsensus()};
        BOOST_TEST_CONTEXT("chain " << ChainTypeToString(chain)) {
            BOOST_CHECK(!consensus.ctam_trunk_s0_tag.empty());
            BOOST_REQUIRE(!consensus.ctam_resize_seed_blob_sha256.empty());
            const auto digest{CtamTrunkHashFromHex(consensus.ctam_resize_seed_blob_sha256)};
            BOOST_CHECK(digest.has_value());
        }
    }
}

BOOST_AUTO_TEST_SUITE_END()
