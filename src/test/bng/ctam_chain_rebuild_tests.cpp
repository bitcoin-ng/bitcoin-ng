// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

//! CtamChainRebuild: the client-side procedure that rebuilds a chain's
//! identity from block bytes.
//!
//! These pin the procedure at the level it actually lives at -- a state machine
//! over CTAM's REST surface -- rather than through a node restart. What they
//! cover is the property the import depends on and cannot check for itself:
//! that deriving each id as the run goes reaches exactly the trunk that
//! replaying the same headers with their ids already known reaches.
//!
//! Every case here mutates the local CTAM daemon's trunk, and leaves it in the
//! zero state. That is the same latitude ctam_rest_client_tests already takes.

#include <common/args.h>
#include <crypto/ctam_client.h>
#include <crypto/ctam_mining.h>
#include <crypto/ctam_trunk_identity.h>
#include <primitives/block.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace {

constexpr unsigned int EASY_ENERGY_DIFFICULTY{0x207fffff};
constexpr int DEFAULT_CTAM_TIMEOUT_MS{5000};

CTAMClientOptions GetCTAMClientOptions()
{
    return {
        .base_url = gArgs.GetArg("-ctamresturl", "http://127.0.0.1:8080/"),
        .timeout_ms = static_cast<int>(gArgs.GetIntArg("-ctamtimeoutms", DEFAULT_CTAM_TIMEOUT_MS)),
    };
}

CTAMDifficultyTriple TestDifficulty(uint32_t context_size)
{
    return {
        .energy_difficulty = EASY_ENERGY_DIFFICULTY,
        .major_ctam_difficulty_context_size = context_size,
        .minor_ctam_difficulty_rounds = CTAMDifficultyTriple::CONSENSUS_MINOR_ROUNDS,
    };
}

//! The id of the block every session here is based on. It stands in for BNG
//! genesis, and like genesis it is committed: the trunk these sessions start
//! from names it at height 0.
uint256 BaseId()
{
    return uint256::FromHex(std::string(64, 'a')).value();
}

//! A header that only has to be replayable, not valid: the state transition
//! CTAM applies does not depend on the digest meeting any target, which is why
//! a rebuild can derive an id before anything has judged the block.
CBlockHeader TestHeader(const uint256& parent, uint32_t height, uint32_t context_size)
{
    CBlockHeader header;
    header.nVersion = 4;
    header.hashPrevBlock = parent;
    header.nTime = 1'700'000'000 + height;
    header.nBits = EASY_ENERGY_DIFFICULTY;
    header.nMajorWorkCtxSize = static_cast<uint16_t>(context_size);
    header.nMinorWorkRounds = CTAMDifficultyTriple::CONSENSUS_MINOR_ROUNDS;
    header.nHeight = height;
    header.nNonce = height;
    return header;
}

//! Put the CTAM server at the base every rebuild in this file starts from:
//! reset to the initial trunk state S0, then commit the stand-in genesis onto
//! it at `(0, BaseId())`. Genesis is an ordinary block, so a rebuild bases
//! itself on a named checkpoint at height 0 like it would at any other height.
uint32_t ResetAndCommitBase(const CtamRestClient& client, uint32_t context_size)
{
    const auto reset{client.AdminReset(context_size, /*persist=*/true)};
    BOOST_REQUIRE_EQUAL(reset.status, "reset");

    const CBlockHeader base{TestHeader(uint256::ZERO, /*height=*/0, context_size)};
    const CtamHeaderMiningWork work{BuildCtamHeaderMiningWork(base)};
    const CtamRestClient::CtamReplayStep step{
        .work_bytes = work.work_bytes,
        .difficulty = TestDifficulty(context_size),
        .bng_height = 0,
        .bng_block_hash = BaseId().ToString(),
    };
    client.ReplayAndCommitRun(std::span{&step, 1});
    return client.Status().context_size;
}

//! Fingerprint the live trunk by what it computes, not by what it reports.
//! Two trunks that answer the same digest for the same message are the same
//! state; heights and hashes are only labels attached to it.
std::string TrunkFingerprint(const CtamRestClient& client, uint32_t context_size)
{
    const std::string probe{"ctam chain rebuild trunk probe"};
    return HexStr(client.CTA_SHA256(MakeUCharSpan(probe), TestDifficulty(context_size)));
}

//! Skip rather than fail when the local daemon is too small to mean anything.
bool ContextIsUsable(uint32_t context_size)
{
    if (context_size >= CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE) return true;
    BOOST_TEST_MESSAGE("skipping ctam_chain_rebuild_tests: local CTAM context_size " +
                       std::to_string(context_size) + " is below the BNG minimum of " +
                       std::to_string(CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE));
    return false;
}

//! One rebuilt block: the header that was replayed and the id the replay
//! produced for it. Standing in for what LoadExternalBlockFile holds.
struct RebuiltBlock {
    CBlockHeader header;
    uint256 id;
};

//! Drive a session across `count` blocks chained off `base`, deriving each id
//! as it goes -- the whole point of the procedure.
std::vector<RebuiltBlock> RebuildChain(CtamChainRebuild& session, const uint256& base,
                                       uint32_t first_height, size_t count, uint32_t context_size)
{
    std::vector<RebuiltBlock> rebuilt;
    uint256 parent{base};
    for (size_t i{0}; i < count; ++i) {
        const uint32_t height{first_height + static_cast<uint32_t>(i)};
        const CBlockHeader header{TestHeader(parent, height, context_size)};
        const CtamHeaderMiningWork work{BuildCtamHeaderMiningWork(header)};
        const CtamChainRebuild::Step step{
            .work_bytes = work.work_bytes,
            .difficulty = TestDifficulty(context_size),
            .bng_height = height,
        };
        const auto digest{session.Advance(step, parent.ToString())};
        BOOST_REQUIRE_MESSAGE(digest.has_value(), "session refused a block extending its own tip");
        const uint256 id{*digest};
        session.Accept(id.ToString());
        rebuilt.push_back({header, id});
        parent = id;
    }
    return rebuilt;
}

//! The counterpart run through the fast-forward, with every id supplied up
//! front -- which is exactly what a rebuild does not have.
void FastForwardChain(const CtamRestClient& client, const std::vector<RebuiltBlock>& blocks,
                      uint32_t context_size)
{
    std::vector<CtamHeaderMiningWork> works;
    std::vector<CtamRestClient::CtamReplayStep> steps;
    works.reserve(blocks.size());
    steps.reserve(blocks.size());
    for (const RebuiltBlock& block : blocks) {
        works.push_back(BuildCtamHeaderMiningWork(block.header));
        steps.push_back(CtamRestClient::CtamReplayStep{
            .work_bytes = works.back().work_bytes,
            .difficulty = TestDifficulty(context_size),
            .bng_height = block.header.nHeight,
            .bng_block_hash = block.id.ToString(),
        });
    }
    client.ReplayAndCommitRun(steps);
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(ctam_chain_rebuild_tests, BasicTestingSetup)

//! The load-bearing property. A rebuild that discovers each id as it goes must
//! land on the same state as a fast-forward that was handed those ids -- and
//! "same state" means it computes the same thing, not that it reports the same
//! labels.
//!
//! It must also land on the same *identity*. Both paths commit one block at a
//! time, so both fold the same number of links over the same per-block deltas:
//! trunk_hash is reproducible across them, which is what lets a reindexed node
//! and a synced node be compared (architecture/16-trunk-hash-and-overlays.md).
BOOST_AUTO_TEST_CASE(rebuild_converges_with_fast_forward)
{
    CtamRestClient client{GetCTAMClientOptions()};
    const uint32_t context_size{client.Status().context_size};
    if (!ContextIsUsable(context_size)) return;

    const uint256 genesis{BaseId()};
    constexpr size_t BLOCKS{20};

    ResetAndCommitBase(client, context_size);
    std::vector<RebuiltBlock> rebuilt;
    uint64_t commits{0};
    {
        CtamChainRebuild session{client, /*base_height=*/0, genesis.ToString()};
        rebuilt = RebuildChain(session, genesis, /*first_height=*/1, BLOCKS, context_size);
        session.Finish();
        BOOST_CHECK_EQUAL(session.BlocksAdvanced(), BLOCKS);
        commits = session.Commits();
    }
    const auto rebuilt_status{client.Status()};
    const std::string rebuilt_fingerprint{TrunkFingerprint(client, context_size)};

    // The cadence: one accepted block, one trunk commit.
    BOOST_CHECK_EQUAL(commits, BLOCKS);
    BOOST_REQUIRE(rebuilt_status.bng_height.has_value());
    BOOST_CHECK_EQUAL(*rebuilt_status.bng_height, BLOCKS);
    BOOST_REQUIRE(rebuilt_status.bng_block_hash.has_value());
    BOOST_CHECK_EQUAL(*rebuilt_status.bng_block_hash, rebuilt.back().id.ToString());

    ResetAndCommitBase(client, context_size);
    FastForwardChain(client, rebuilt, context_size);
    const auto replayed_status{client.Status()};
    const std::string replayed_fingerprint{TrunkFingerprint(client, context_size)};

    BOOST_CHECK_EQUAL(rebuilt_fingerprint, replayed_fingerprint);
    BOOST_REQUIRE(replayed_status.bng_height.has_value());
    BOOST_CHECK_EQUAL(*replayed_status.bng_height, *rebuilt_status.bng_height);
    BOOST_CHECK_EQUAL(*replayed_status.bng_block_hash, *rebuilt_status.bng_block_hash);
    BOOST_CHECK_EQUAL(CtamTrunkHashToHex(replayed_status.trunk_hash),
                      CtamTrunkHashToHex(rebuilt_status.trunk_hash));

    ResetAndCommitBase(client, context_size);
}

//! A block the caller refuses must leave the session exactly where it was, so
//! the next block still extends the same tip. This is the case observe_step
//! cannot express: it only observes, and by the time it runs the fast-forward
//! has already consumed the step.
BOOST_AUTO_TEST_CASE(discarded_block_does_not_move_the_tip)
{
    CtamRestClient client{GetCTAMClientOptions()};
    const uint32_t context_size{client.Status().context_size};
    if (!ContextIsUsable(context_size)) return;

    const uint256 genesis{BaseId()};
    ResetAndCommitBase(client, context_size);

    CtamChainRebuild session{client, /*base_height=*/0, genesis.ToString()};
    const auto accepted{RebuildChain(session, genesis, /*first_height=*/1, 3, context_size)};
    const std::string tip_before{session.TipHash()};
    const uint64_t height_before{session.TipHeight()};
    const uint64_t advanced_before{session.BlocksAdvanced()};

    // A competing block at the same height, off the same parent.
    CBlockHeader rival{TestHeader(accepted.back().header.hashPrevBlock, accepted.back().header.nHeight, context_size)};
    rival.nNonce = 0xdeadbeef;
    BOOST_REQUIRE(rival != accepted.back().header);

    // It does not extend the tip, so the session declines it outright and the
    // caller is told to use the ordinary per-header path instead.
    {
        const CtamHeaderMiningWork work{BuildCtamHeaderMiningWork(rival)};
        const CtamChainRebuild::Step step{
            .work_bytes = work.work_bytes,
            .difficulty = TestDifficulty(context_size),
            .bng_height = rival.nHeight,
        };
        BOOST_CHECK(!session.Advance(step, rival.hashPrevBlock.ToString()).has_value());
    }

    // A block that does extend the tip, hashed and then thrown away.
    {
        const CBlockHeader rejected{TestHeader(accepted.back().id, height_before + 1, context_size)};
        const CtamHeaderMiningWork work{BuildCtamHeaderMiningWork(rejected)};
        const CtamChainRebuild::Step step{
            .work_bytes = work.work_bytes,
            .difficulty = TestDifficulty(context_size),
            .bng_height = height_before + 1,
        };
        BOOST_REQUIRE(session.Advance(step, session.TipHash()).has_value());
        session.Discard();
    }

    BOOST_CHECK_EQUAL(session.TipHash(), tip_before);
    BOOST_CHECK_EQUAL(session.TipHeight(), height_before);
    BOOST_CHECK_EQUAL(session.BlocksAdvanced(), advanced_before);

    // And the run carries on from that unchanged tip.
    const auto resumed{RebuildChain(session, accepted.back().id, static_cast<uint32_t>(height_before) + 1, 2, context_size)};
    session.Finish();
    const auto status{client.Status()};
    BOOST_REQUIRE(status.bng_block_hash.has_value());
    BOOST_CHECK_EQUAL(*status.bng_block_hash, resumed.back().id.ToString());

    ResetAndCommitBase(client, context_size);
}

//! An abandoned session leaves the trunk on the last block the caller
//! *accepted*, and never on one it did not. That prefix is a shorter prefix of
//! the same chain, which ordinary reconciliation replays forward -- a trunk
//! carrying a block nobody adopted would not be.
BOOST_AUTO_TEST_CASE(abandoned_session_keeps_only_what_was_accepted)
{
    CtamRestClient client{GetCTAMClientOptions()};
    const uint32_t context_size{client.Status().context_size};
    if (!ContextIsUsable(context_size)) return;

    const uint256 genesis{BaseId()};
    ResetAndCommitBase(client, context_size);

    std::vector<RebuiltBlock> accepted;
    {
        CtamChainRebuild session{client, /*base_height=*/0, genesis.ToString()};
        accepted = RebuildChain(session, genesis, /*first_height=*/1, 3, context_size);
        BOOST_CHECK_EQUAL(session.Commits(), 3U);

        // Hashed but never accepted, and then the session goes away.
        const CBlockHeader unadopted{TestHeader(accepted.back().id, 4, context_size)};
        const CtamHeaderMiningWork work{BuildCtamHeaderMiningWork(unadopted)};
        const CtamChainRebuild::Step step{
            .work_bytes = work.work_bytes,
            .difficulty = TestDifficulty(context_size),
            .bng_height = 4,
        };
        BOOST_REQUIRE(session.Advance(step, accepted.back().id.ToString()).has_value());
    }

    const auto status{client.Status()};
    BOOST_REQUIRE(status.bng_height.has_value());
    BOOST_CHECK_EQUAL(*status.bng_height, 3U);
    BOOST_REQUIRE(status.bng_block_hash.has_value());
    BOOST_CHECK_EQUAL(*status.bng_block_hash, accepted.back().id.ToString());
    // The overlay carrying the unadopted block is released, not leaked.
    BOOST_CHECK_EQUAL(status.branch_count, 0U);

    ResetAndCommitBase(client, context_size);
}

//! The trunk is the base; the session refuses to start anywhere else. A
//! rebuild that began on a stale trunk would derive every id against the wrong
//! state and produce a chain that looks fine and is not.
BOOST_AUTO_TEST_CASE(session_refuses_a_base_the_trunk_is_not_on)
{
    CtamRestClient client{GetCTAMClientOptions()};
    const uint32_t context_size{client.Status().context_size};
    if (!ContextIsUsable(context_size)) return;

    const uint256 genesis{BaseId()};
    ResetAndCommitBase(client, context_size);

    // The trunk is the zero state, so any non-zero base is a lie.
    BOOST_CHECK_THROW((CtamChainRebuild{client, /*base_height=*/7, genesis.ToString()}), std::runtime_error);

    // Advance a real trunk, then claim the wrong id for it.
    std::vector<RebuiltBlock> rebuilt;
    {
        CtamChainRebuild session{client, /*base_height=*/0, genesis.ToString()};
        rebuilt = RebuildChain(session, genesis, /*first_height=*/1, 2, context_size);
        session.Finish();
    }
    BOOST_CHECK_THROW((CtamChainRebuild{client, /*base_height=*/2, genesis.ToString()}), std::runtime_error);
    // And the zero state is no longer available as a base either.
    BOOST_CHECK_THROW((CtamChainRebuild{client, /*base_height=*/0, genesis.ToString()}), std::runtime_error);
    // The truthful base is accepted.
    BOOST_CHECK_NO_THROW((CtamChainRebuild{client, /*base_height=*/2, rebuilt.back().id.ToString()}));

    ResetAndCommitBase(client, context_size);
}

//! A step that skips a height is a caller bug, not a fork: the branch would
//! silently label the wrong state.
BOOST_AUTO_TEST_CASE(session_refuses_a_height_gap)
{
    CtamRestClient client{GetCTAMClientOptions()};
    const uint32_t context_size{client.Status().context_size};
    if (!ContextIsUsable(context_size)) return;

    const uint256 genesis{BaseId()};
    ResetAndCommitBase(client, context_size);

    CtamChainRebuild session{client, /*base_height=*/0, genesis.ToString()};
    const CBlockHeader header{TestHeader(genesis, /*height=*/5, context_size)};
    const CtamHeaderMiningWork work{BuildCtamHeaderMiningWork(header)};
    const CtamChainRebuild::Step step{
        .work_bytes = work.work_bytes,
        .difficulty = TestDifficulty(context_size),
        .bng_height = 5,
    };
    BOOST_CHECK_THROW(session.Advance(step, genesis.ToString()), std::runtime_error);

    ResetAndCommitBase(client, context_size);
}

//! Every block lands on its own checkpoint as the session goes, rather than at
//! some later boundary. GIP-0003 changes a work dial only at an epoch boundary,
//! and a commit that straddled one could not be rewound to the state either
//! dial setting applies to; per-block commits make that impossible to get
//! wrong, and give the rewind journal one operand per block.
BOOST_AUTO_TEST_CASE(every_accepted_block_gets_its_own_checkpoint)
{
    CtamRestClient client{GetCTAMClientOptions()};
    const uint32_t context_size{client.Status().context_size};
    if (!ContextIsUsable(context_size)) return;

    const uint256 genesis{BaseId()};
    ResetAndCommitBase(client, context_size);

    CtamChainRebuild session{client, /*base_height=*/0, genesis.ToString()};
    const auto first{RebuildChain(session, genesis, /*first_height=*/1, 3, context_size)};
    BOOST_CHECK_EQUAL(session.Commits(), 3U);
    {
        // Mid-run, with no Finish() yet: the trunk already names the third
        // block, because accepting it committed it.
        const auto mid{client.Status()};
        BOOST_REQUIRE(mid.bng_height.has_value());
        BOOST_CHECK_EQUAL(*mid.bng_height, 3U);
        BOOST_REQUIRE(mid.bng_block_hash.has_value());
        BOOST_CHECK_EQUAL(*mid.bng_block_hash, first.back().id.ToString());
    }

    const auto rest{RebuildChain(session, first.back().id, /*first_height=*/4, 3, context_size)};
    session.Finish();
    BOOST_CHECK_EQUAL(session.Commits(), 6U);
    BOOST_CHECK_EQUAL(session.BlocksAdvanced(), 6U);
    const auto status{client.Status()};
    BOOST_REQUIRE(status.bng_height.has_value());
    BOOST_CHECK_EQUAL(*status.bng_height, 6U);
    BOOST_CHECK_EQUAL(*status.bng_block_hash, rest.back().id.ToString());

    ResetAndCommitBase(client, context_size);
}

BOOST_AUTO_TEST_SUITE_END()
