// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chainparams.h>
#include <consensus/params.h>
#include <crypto/ctam_client.h>
#include <crypto/ctam_trunk_identity.h>
#include <crypto/sha256.h>
#include <node/ctam_sync.h>
#include <primitives/block.h>
#include <test/util/setup_common.h>

#include <boost/test/unit_test.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

/**
 * The two questions a `GET /status` response answers, and the two predicates
 * that answer them.
 *
 * The CTAM server reports two identities, and the split is the whole subject of
 * this file:
 *
 *  - `network_s0_hash` -- **which network is this server on?** A per-network
 *    constant that nothing the chain does moves. `node::CheckCtamNetworkIdentity()`
 *    compares it against S0 derived from `chainparams` alone, which is what makes
 *    it an identity: nothing in the local derivation is read from the server.
 *  - `trunk_hash` -- **where is that server's trunk?** `node::CtamIsAtInitialState()`
 *    asks whether it is still at the initial state, i.e. whether
 *    `trunk_hash == network_s0_hash` -- both values off one response, nothing
 *    recomputed.
 *
 * **Path A** is `IndependentS0()` below: this test's own implementation of the
 * identity encoding, written from the contract rather than by calling the
 * production helper. It assembles the preimage byte by byte and doubles the tag
 * digest by hand, so it shares no code with Path B and cannot inherit a bug
 * from it.
 *
 * **Path B** is the production code, fed synthesized `StatusResult`s so every
 * branch is reachable without a server.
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
 *   TaggedHash(tag, floor_context_size:u64le || blob[32] || seed_empty_trunk:u8)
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
                            const CtamTrunkHash& blob, bool seed_empty_trunk)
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
    msg.push_back(seed_empty_trunk ? 1 : 0);

    CtamTrunkHash out{};
    CSHA256()
        .Write(tag_digest, sizeof(tag_digest))
        .Write(tag_digest, sizeof(tag_digest))
        .Write(msg.data(), msg.size())
        .Finalize(out.data());
    return out;
}

/**
 * A `GET /status` response from a server on the network described by
 * (tag, blob, fill), sitting at its own initial state.
 *
 * `network_s0_hash` comes from Path A, so the network-identity assertions below
 * meet the production code through an independently derived value rather than
 * through `ComputeCtamS0` compared against itself. `trunk_hash` is then set
 * equal to it, which is what a freshly reset server at the floor reports.
 *
 * Only the fields the predicates read are meaningful; the rest are filled to
 * plausible values so a reader does not mistake a zero for a claim.
 */
CtamRestClient::StatusResult StatusAtOwnS0(std::string_view tag,
                                           std::string_view blob_hex,
                                           bool seed_empty_trunk)
{
    CtamRestClient::StatusResult status{};
    status.ctam_version = "0.7.2";
    status.status = "running";
    status.context_size = CTAM_S0_FLOOR_CONTEXT_SIZE;
    status.backing_context_size = CTAM_S0_FLOOR_CONTEXT_SIZE;
    status.required_backing_context_size = CTAM_S0_FLOOR_CONTEXT_SIZE;
    status.min_context_size = CTAM_S0_FLOOR_CONTEXT_SIZE;
    status.resize_seed_blob_sha256 = std::string{blob_hex};
    status.seed_empty_trunk = seed_empty_trunk;
    status.state_in_sync = true;
    status.network_s0_hash =
        IndependentS0(tag, CTAM_S0_FLOOR_CONTEXT_SIZE, Blob(blob_hex), seed_empty_trunk);
    status.trunk_hash = status.network_s0_hash;
    return status;
}

//! Regtest's own pins, read from chainparams rather than restated here, so a
//! change to the network's CTAM identity reaches these tests.
CtamRestClient::StatusResult StatusAtNetworkS0(const Consensus::Params& consensus)
{
    return StatusAtOwnS0(consensus.ctam_trunk_s0_tag,
                         consensus.ctam_resize_seed_blob_sha256,
                         consensus.ctam_seed_empty_trunk);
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
    const auto status{StatusAtNetworkS0(consensus)};

    BOOST_CHECK(node::CheckCtamNetworkIdentity(status, consensus));
    // Anchored to the constant, not merely to the other path: this is the value
    // a live server reports and the Python side pins.
    BOOST_CHECK_EQUAL(CtamTrunkHashToHex(status.network_s0_hash),
                      "c5a1b4c390b9a2a4ea261c1f77e236fea035c7cb5ac5cd57323891fb84dc0ad9");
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
    const auto status{StatusAtOwnS0(consensus.ctam_trunk_s0_tag, FOREIGN_BLOB,
                                    consensus.ctam_seed_empty_trunk)};

    BOOST_CHECK(!node::CheckCtamNetworkIdentity(status, consensus));
    // Self-consistent, and that is the point: the other predicate cannot help.
    BOOST_CHECK(node::CtamIsAtInitialState(status, consensus));
}

/**
 * A server that fills a fresh trunk where this network zeroes it is refused.
 *
 * `always_preseed_random_state` is `false` in the server's own code and `true`
 * in its shipped `config.toml`, so this is the one-line misconfiguration of
 * starting CTAM with that file. Same blob, opposite flag, materially different
 * trunk contents -- which is why the flag is in the preimage: without it the two
 * would compute an identical value.
 */
BOOST_AUTO_TEST_CASE(handshake_rejects_a_flipped_seeding_flag)
{
    const auto& consensus{Params().GetConsensus()};
    const auto status{StatusAtOwnS0(consensus.ctam_trunk_s0_tag,
                                    consensus.ctam_resize_seed_blob_sha256,
                                    !consensus.ctam_seed_empty_trunk)};

    BOOST_CHECK(!node::CheckCtamNetworkIdentity(status, consensus));
    BOOST_CHECK(node::CtamIsAtInitialState(status, consensus));
}

//! A future encoding bump (`/1` -> `/2`) must not silently agree with the old
//! one. That is the whole reason the tag carries a version and lives in
//! chainparams rather than in a header constant.
BOOST_AUTO_TEST_CASE(handshake_rejects_a_foreign_domain_tag)
{
    const auto& consensus{Params().GetConsensus()};
    const auto status{StatusAtOwnS0("BNG/CTAM/TrunkS0/2",
                                    consensus.ctam_resize_seed_blob_sha256,
                                    consensus.ctam_seed_empty_trunk)};

    BOOST_CHECK(!node::CheckCtamNetworkIdentity(status, consensus));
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
    auto status{StatusAtNetworkS0(consensus)};

    status.network_s0_hash = IndependentS0(consensus.ctam_trunk_s0_tag,
                                           CTAM_S0_FLOOR_CONTEXT_SIZE + 1,
                                           Blob(consensus.ctam_resize_seed_blob_sha256),
                                           consensus.ctam_seed_empty_trunk);
    BOOST_CHECK(!node::CheckCtamNetworkIdentity(status, consensus));
}

/**
 * The identity survives everything the chain does to the trunk.
 *
 * This is the property that makes it an identity at all. A check that stopped
 * holding after the first retarget or the first commit would be a startup
 * formality rather than a contract, so both are asserted here even though the
 * handshake itself runs only once.
 */
BOOST_AUTO_TEST_CASE(network_identity_survives_resize_and_commit)
{
    const auto& consensus{Params().GetConsensus()};
    auto status{StatusAtNetworkS0(consensus)};

    // A retarget of the memory dial: the trunk grows, the network does not.
    status.context_size = CTAM_S0_FLOOR_CONTEXT_SIZE + 4;
    status.backing_context_size = status.context_size;
    BOOST_CHECK(node::CheckCtamNetworkIdentity(status, consensus));

    // A commit chains trunk_hash forward; network_s0_hash is untouched.
    status.trunk_hash = Blob(FOREIGN_BLOB);
    status.bng_height = 101;
    status.bng_block_hash = std::string(64, 'a');
    BOOST_CHECK(node::CheckCtamNetworkIdentity(status, consensus));
    BOOST_CHECK(!node::CtamIsAtInitialState(status, consensus));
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

    BOOST_CHECK(node::CheckCtamNetworkIdentity(StatusAtOwnS0(consensus.ctam_trunk_s0_tag,
                                                             FOREIGN_BLOB,
                                                             consensus.ctam_seed_empty_trunk),
                                               unpinned));
}

//! The mismatch message names the four inputs, because one hash comparison
//! cannot say which of them differs and the operator's next step is to edit a
//! config file.
BOOST_AUTO_TEST_CASE(mismatch_message_names_the_inputs)
{
    const auto& consensus{Params().GetConsensus()};
    const auto status{StatusAtOwnS0(consensus.ctam_trunk_s0_tag, FOREIGN_BLOB,
                                    !consensus.ctam_seed_empty_trunk)};
    const std::string message{node::CtamNetworkIdentityMismatchMessage(status, consensus)};

    BOOST_CHECK(message.find(CtamTrunkHashToHex(status.network_s0_hash)) != std::string::npos);
    BOOST_CHECK(message.find(consensus.ctam_trunk_s0_tag) != std::string::npos);
    BOOST_CHECK(message.find(consensus.ctam_resize_seed_blob_sha256) != std::string::npos);
    BOOST_CHECK(message.find(FOREIGN_BLOB) != std::string::npos);
    BOOST_CHECK(message.find("seed_empty_trunk") != std::string::npos);
}

// ---------------------------------------------------------------------------
// Where is that server's trunk?
// ---------------------------------------------------------------------------

//! The predicate accepts a trunk that has committed nothing since its reset.
BOOST_AUTO_TEST_CASE(predicate_accepts_the_initial_state)
{
    const auto& consensus{Params().GetConsensus()};
    BOOST_CHECK(node::CtamIsAtInitialState(StatusAtNetworkS0(consensus), consensus));
}

//! A trunk that moved is not at the initial state. This is the case the
//! predicate has always caught, and the baseline the negatives are interesting
//! relative to.
BOOST_AUTO_TEST_CASE(predicate_rejects_a_trunk_that_committed)
{
    const auto& consensus{Params().GetConsensus()};
    auto status{StatusAtNetworkS0(consensus)};

    // A commit chains the identity forward; any other value stands in for it.
    status.trunk_hash = Blob(FOREIGN_BLOB);
    status.bng_height = 1;
    status.bng_block_hash = std::string(64, 'a');

    BOOST_CHECK(!node::CtamIsAtInitialState(status, consensus));
}

/**
 * A response claiming the initial state while carrying a checkpoint is refused.
 *
 * No correct server can produce it: a trunk at the initial state has had no
 * block hashed into it, a reset clears the metadata, and every commit moves
 * `trunk_hash` off the origin. The identity is established first, by the hash;
 * this is the invariant *given* that, not evidence for it. Inferring the initial
 * state *from* missing height is the bug spec/08 exists to correct -- requiring
 * missing height *given* it is fail-closed.
 */
BOOST_AUTO_TEST_CASE(predicate_rejects_a_self_contradictory_status)
{
    const auto& consensus{Params().GetConsensus()};

    auto with_height{StatusAtNetworkS0(consensus)};
    with_height.bng_height = 7;
    BOOST_CHECK(!node::CtamIsAtInitialState(with_height, consensus));

    auto with_hash{StatusAtNetworkS0(consensus)};
    with_hash.bng_block_hash = std::string(64, 'b');
    BOOST_CHECK(!node::CtamIsAtInitialState(with_hash, consensus));
}

/**
 * The predicate answers about the trunk, never about the network.
 *
 * A foreign server at its own initial state passes here, and must: both sides of
 * the comparison come from that server. Recorded as an assertion rather than a
 * comment because it is the one thing that could tempt a reader to fold the two
 * predicates back together -- and folding them would put a per-network constant
 * back into a per-block code path.
 */
BOOST_AUTO_TEST_CASE(predicate_says_nothing_about_the_network)
{
    const auto& consensus{Params().GetConsensus()};
    const auto foreign{StatusAtOwnS0("BNG/CTAM/SomeOtherNetwork/1", FOREIGN_BLOB, true)};

    BOOST_CHECK(node::CtamIsAtInitialState(foreign, consensus));
    BOOST_CHECK(!node::CheckCtamNetworkIdentity(foreign, consensus));
}

/**
 * A resize alone does not move the trunk off the initial state.
 *
 * The equality is against a constant, not against anything derived from the live
 * `context_size`, so the answer depends on commits and nothing else.
 */
BOOST_AUTO_TEST_CASE(predicate_is_unmoved_by_a_resize)
{
    const auto& consensus{Params().GetConsensus()};
    auto status{StatusAtNetworkS0(consensus)};

    status.context_size = CTAM_S0_FLOOR_CONTEXT_SIZE + 1;
    status.backing_context_size = status.context_size;
    BOOST_CHECK(node::CtamIsAtInitialState(status, consensus));
}

BOOST_AUTO_TEST_SUITE_END()
