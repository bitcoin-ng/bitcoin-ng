// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <common/args.h>
#include <common/system.h>
#include <crypto/ctam_client.h>
#include <crypto/ctam_mining.h>
#include <crypto/ctam_sha256.h>
#include <primitives/block.h>
#include <test/util/setup_common.h>
#include <univalue.h>

#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>

namespace {

constexpr unsigned int DEFAULT_ENERGY_DIFFICULTY{0x1d00ffff};
constexpr unsigned int EASY_ENERGY_DIFFICULTY{0x207fffff};
constexpr int DEFAULT_CTAM_TIMEOUT_MS{5000};

CTAMClientOptions GetCTAMClientOptions()
{
    return {
        .base_url = gArgs.GetArg("-ctamresturl", "http://127.0.0.1:8080/"),
        .timeout_ms = static_cast<int>(gArgs.GetIntArg("-ctamtimeoutms", DEFAULT_CTAM_TIMEOUT_MS)),
    };
}

CTAMDifficultyTriple GetTestDifficulty(uint32_t context_size)
{
    return {
        .energy_difficulty = DEFAULT_ENERGY_DIFFICULTY,
        .major_ctam_difficulty_context_size = context_size,
        .minor_ctam_difficulty_rounds = CTAMDifficultyTriple::CONSENSUS_MINOR_ROUNDS,
    };
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(ctam_rest_client_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(csha256_smoke)
{
    CtamRestClient client{GetCTAMClientOptions()};

    const UniValue health = client.Health();
    BOOST_REQUIRE_MESSAGE(health.exists("test") && health["test"].isStr(), "CTAM health response is missing the test field");
    BOOST_CHECK_EQUAL(health["test"].get_str(), "ok");
    BOOST_REQUIRE_MESSAGE(health.exists("context_size") && health["context_size"].isNum(), "CTAM health response is missing the context_size field");
    const auto context_size = static_cast<uint32_t>(health["context_size"].getInt<int64_t>());
    if (context_size < CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE) {
        BOOST_TEST_MESSAGE("skipping ctam_rest_client_tests: local CTAM context_size " + std::to_string(context_size) +
                           " is below the BNG minimum of " + std::to_string(CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE) +
                           " (~16 MiB)");
        return;
    }

    const std::string message{"ctam csha256 smoke"};
    const auto difficulty = GetTestDifficulty(context_size);

    const auto direct_digest = client.CTA_SHA256(MakeUCharSpan(message), difficulty);
    BOOST_CHECK(std::any_of(direct_digest.begin(), direct_digest.end(), [](unsigned char byte) { return byte != 0; }));

    CCTAMSHA256 csha256{client, difficulty};
    std::array<unsigned char, CCTAMSHA256::OUTPUT_SIZE> wrapped_digest{};
    csha256.Write(reinterpret_cast<const unsigned char*>(message.data()), message.size());
    csha256.Finalize(wrapped_digest.data());

    BOOST_CHECK(std::equal(direct_digest.begin(), direct_digest.end(), wrapped_digest.begin()));
}

BOOST_AUTO_TEST_CASE(status_and_kept_branch_commit_smoke)
{
    CtamRestClient client{GetCTAMClientOptions()};

    const auto status = client.Status();
    BOOST_CHECK_EQUAL(status.status, "running");
    if (status.context_size < CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE) {
        BOOST_TEST_MESSAGE("skipping ctam_rest_client_tests: local CTAM context_size " + std::to_string(status.context_size) +
                           " is below the BNG minimum of " + std::to_string(CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE) +
                           " (~16 MiB)");
        return;
    }

    const std::string message{"ctam kept branch replay smoke"};
    const auto difficulty = GetTestDifficulty(status.context_size);
    const auto replay = client.PostCtaSha256MessageKeepBranch(MakeUCharSpan(message), difficulty);

    BOOST_CHECK(std::any_of(replay.digest.begin(), replay.digest.end(), [](unsigned char byte) { return byte != 0; }));
    BOOST_CHECK_GT(replay.branch_key, 0U);
    BOOST_CHECK(replay.branch_kept);
    BOOST_CHECK_EQUAL(replay.injection_rounds_difficulty, difficulty.minor_ctam_difficulty_rounds);

    const auto before_commit = client.Status();
    const auto commit = client.CommitBranch(replay.branch_key);
    BOOST_CHECK_EQUAL(commit.status, "committed");

    const auto committed_status = client.Status();
    // The trunk identity is no longer the committed branch's key: since
    // CTAM-0008 it chains from the previous identity and a digest of the
    // committed delta. What a commit must do is *move* it, and move it off S0.
    BOOST_CHECK(committed_status.trunk_hash != before_commit.trunk_hash);
    BOOST_CHECK(!CtamStatusIsAtInitialState(committed_status));
    BOOST_CHECK_EQUAL(committed_status.branch_count, 0U);
}

BOOST_AUTO_TEST_CASE(admin_context_resize_smoke)
{
    CtamRestClient client{GetCTAMClientOptions()};

    BOOST_CHECK_THROW(client.AdminResizeContext(CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE - 1), std::runtime_error);
    BOOST_CHECK_THROW(client.AdminResizeContext(CTAMDifficultyTriple::MAX_MAJOR_CONTEXT_SIZE + 1), std::runtime_error);

    const auto before = client.Status();
    if (before.context_size + 2 > CTAMDifficultyTriple::MAX_MAJOR_CONTEXT_SIZE) {
        BOOST_TEST_MESSAGE("skipping admin_context_resize_smoke: local CTAM context_size " +
                           std::to_string(before.context_size) + " is too close to the daemon ceiling");
        return;
    }
    const uint32_t grown{before.context_size + 2};

    const auto grow = client.AdminResizeContext(grown);
    BOOST_CHECK_EQUAL(grow.old_context_size, before.context_size);
    BOOST_CHECK_EQUAL(grow.new_context_size, grown);

    // Resize must be non-destructive: the BNG checkpoint survives.
    const auto grown_status = client.Status();
    BOOST_CHECK_EQUAL(grown_status.context_size, grown);
    BOOST_CHECK(grown_status.bng_height == before.bng_height);
    BOOST_CHECK(grown_status.bng_block_hash == before.bng_block_hash);

    // The trunk identity behaves differently either side of the first commit,
    // and the difference is the point rather than an inconsistency. S0 is a
    // function of context_size, so an uncommitted machine's identity is
    // *re-derived* by a resize; a machine with history keeps its chained
    // identity, which names the last committed trunk and not the live size.
    // (CTAM-0008 §2. BNG's mining bootstrap is reset-then-resize, so the first
    // branch is the one that actually runs.)
    if (CtamStatusIsAtInitialState(before)) {
        BOOST_CHECK(CtamStatusIsAtInitialState(grown_status));
        BOOST_CHECK(grown_status.trunk_hash != before.trunk_hash);
    } else {
        BOOST_CHECK(grown_status.trunk_hash == before.trunk_hash);
    }

    // EnsureContextSize: no-op at the live size, shrink back on mismatch.
    const auto ensured_noop = client.EnsureContextSize(grown);
    BOOST_CHECK_EQUAL(ensured_noop.context_size, grown);
    const auto ensured_back = client.EnsureContextSize(before.context_size);
    BOOST_CHECK_EQUAL(ensured_back.context_size, before.context_size);
    // Back at the original size, the identity is back to what it was -- by
    // re-derivation at S0, or by never having moved once committed.
    BOOST_CHECK(client.Status().trunk_hash == before.trunk_hash);
}

BOOST_AUTO_TEST_CASE(csha256_mining_smoke)
{
    CtamRestClient client{GetCTAMClientOptions()};

    const UniValue health = client.Health();
    BOOST_REQUIRE_MESSAGE(health.exists("context_size") && health["context_size"].isNum(), "CTAM health response is missing the context_size field");
    const auto context_size = static_cast<uint32_t>(health["context_size"].getInt<int64_t>());
    if (context_size < CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE) {
        BOOST_TEST_MESSAGE("skipping ctam_rest_client_tests: local CTAM context_size " + std::to_string(context_size) +
                           " is below the BNG minimum of " + std::to_string(CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE) +
                           " (~16 MiB)");
        return;
    }

    const CTAMDifficultyTriple difficulty{
        .energy_difficulty = EASY_ENERGY_DIFFICULTY,
        .major_ctam_difficulty_context_size = context_size,
        .minor_ctam_difficulty_rounds = CTAMDifficultyTriple::CONSENSUS_MINOR_ROUNDS,
    };

    std::array<unsigned char, 16> work_bytes{};
    const auto result = client.MineCSHA256(work_bytes, /*nonce_offset=*/0, /*nonce_start=*/0, /*nonce_end=*/4095, difficulty);

    BOOST_REQUIRE(result.found);
    BOOST_REQUIRE(result.digest.has_value());
    BOOST_REQUIRE(result.winning_nonce.has_value());
    BOOST_CHECK_GE(*result.winning_nonce, 0U);
    BOOST_CHECK_LE(*result.winning_nonce, 4095U);
    BOOST_CHECK_EQUAL(result.nonce_start, 0U);
    BOOST_CHECK_EQUAL(result.nonce_end, 4095U);
    BOOST_CHECK_EQUAL(result.nonce_offset, 0U);
    BOOST_CHECK_GT(result.attempts, 0U);
    BOOST_CHECK_LE(result.attempts, 4096U);
    BOOST_CHECK(std::any_of(result.digest->begin(), result.digest->end(), [](unsigned char byte) { return byte != 0; }));
}

BOOST_AUTO_TEST_CASE(csha256_header_mining_smoke)
{
    CtamRestClient client{GetCTAMClientOptions()};

    const UniValue health = client.Health();
    BOOST_REQUIRE_MESSAGE(health.exists("context_size") && health["context_size"].isNum(), "CTAM health response is missing the context_size field");
    const auto context_size = static_cast<uint32_t>(health["context_size"].getInt<int64_t>());
    if (context_size < CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE) {
        BOOST_TEST_MESSAGE("skipping ctam_rest_client_tests: local CTAM context_size " + std::to_string(context_size) +
                           " is below the BNG minimum of " + std::to_string(CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE) +
                           " (~16 MiB)");
        return;
    }

    const CTAMDifficultyTriple difficulty{
        .energy_difficulty = EASY_ENERGY_DIFFICULTY,
        .major_ctam_difficulty_context_size = context_size,
        .minor_ctam_difficulty_rounds = CTAMDifficultyTriple::CONSENSUS_MINOR_ROUNDS,
    };

    CBlockHeader header;
    header.nVersion = 4;
    header.nTime = 1'700'000'000;
    header.nBits = difficulty.energy_difficulty;
    header.nMajorWorkCtxSize = difficulty.major_ctam_difficulty_context_size;
    header.nMinorWorkRounds = difficulty.minor_ctam_difficulty_rounds;
    header.nNonce = 0;

    const CtamHeaderMiningWork work = BuildCtamHeaderMiningWork(header);
    BOOST_CHECK_EQUAL(work.work_bytes.size(), BNG_HEADER_V2_SIZE);
    BOOST_CHECK_EQUAL(work.nonce_offset, BNG_HEADER_V2_NONCE_OFFSET);

    const auto result = client.MineCSHA256(work.work_bytes,
                                           work.nonce_offset,
                                           /*nonce_start=*/0,
                                           /*nonce_end=*/4095,
                                           difficulty);

    BOOST_REQUIRE(result.found);
    BOOST_REQUIRE(result.digest.has_value());
    BOOST_REQUIRE(result.winning_nonce.has_value());
    BOOST_CHECK_LE(*result.winning_nonce, 4095U);
    BOOST_CHECK_EQUAL(result.nonce_offset, BNG_HEADER_V2_NONCE_OFFSET);
    BOOST_CHECK_GT(result.attempts, 0U);
    BOOST_CHECK(std::any_of(result.digest->begin(), result.digest->end(), [](unsigned char byte) { return byte != 0; }));
}

BOOST_AUTO_TEST_CASE(csha256_mining_job_smoke)
{
    CtamRestClient client{GetCTAMClientOptions()};

    const UniValue health = client.Health();
    BOOST_REQUIRE_MESSAGE(health.exists("context_size") && health["context_size"].isNum(), "CTAM health response is missing the context_size field");
    const auto context_size = static_cast<uint32_t>(health["context_size"].getInt<int64_t>());
    if (context_size < CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE) {
        BOOST_TEST_MESSAGE("skipping ctam_rest_client_tests: local CTAM context_size " + std::to_string(context_size) +
                           " is below the BNG minimum of " + std::to_string(CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE) +
                           " (~16 MiB)");
        return;
    }

    const CTAMDifficultyTriple difficulty{
        .energy_difficulty = EASY_ENERGY_DIFFICULTY,
        .major_ctam_difficulty_context_size = context_size,
        .minor_ctam_difficulty_rounds = CTAMDifficultyTriple::CONSENSUS_MINOR_ROUNDS,
    };

    CBlockHeader header;
    header.nVersion = 4;
    header.nTime = 1'700'000'000;
    header.nBits = difficulty.energy_difficulty;
    header.nMajorWorkCtxSize = difficulty.major_ctam_difficulty_context_size;
    header.nMinorWorkRounds = difficulty.minor_ctam_difficulty_rounds;
    header.nNonce = 0;

    const CtamHeaderMiningWork work = BuildCtamHeaderMiningWork(header);
    const auto started = client.StartMiningJob(work.work_bytes,
                                               work.nonce_offset,
                                               /*nonce_start=*/0,
                                               /*nonce_end=*/4095,
                                               difficulty);

    BOOST_CHECK(!started.job_id.empty());
    BOOST_CHECK_EQUAL(started.status, "running");
    BOOST_CHECK(!started.IsTerminal());
    BOOST_CHECK_EQUAL(started.nonce_offset, work.nonce_offset);
    BOOST_CHECK_EQUAL(started.energy_difficulty, difficulty.energy_difficulty);
    BOOST_CHECK_EQUAL(started.major_ctam_difficulty_context_size, difficulty.major_ctam_difficulty_context_size);
    BOOST_CHECK_EQUAL(started.minor_ctam_difficulty_rounds, difficulty.minor_ctam_difficulty_rounds);

    CtamRestClient::MiningJob job = started;
    for (int i = 0; i < 100 && !job.IsTerminal(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds{10});
        job = client.GetMiningJob(started.job_id);
    }

    BOOST_REQUIRE_EQUAL(job.status, "completed");
    BOOST_REQUIRE(job.found);
    BOOST_REQUIRE(job.digest.has_value());
    BOOST_REQUIRE(job.winning_nonce.has_value());
    BOOST_CHECK_LE(*job.winning_nonce, 4095U);
    BOOST_CHECK_GT(job.attempts, 0U);
    BOOST_CHECK_LE(job.attempts, 4096U);
    BOOST_CHECK(std::any_of(job.digest->begin(), job.digest->end(), [](unsigned char byte) { return byte != 0; }));
}

BOOST_AUTO_TEST_SUITE_END()
