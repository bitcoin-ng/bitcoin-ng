// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chain.h>
#include <chainparams.h>
#include <common/args.h>
#include <compat/compat.h>
#include <crypto/ctam_client.h>
#include <node/context.h>
#include <crypto/ctam_trunk_identity.h>
#include <node/ctam_miner.h>
#include <pow.h>
#include <primitives/block.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <univalue.h>
#include <util/strencodings.h>
#include <util/string.h>

#include <boost/test/unit_test.hpp>

#include <event2/buffer.h>
#include <event2/event.h>
#include <event2/http.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <exception>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr uint32_t EASY_ENERGY_DIFFICULTY{0x207fffff};
constexpr uint32_t CTAM_CONTEXT_SIZE{27};
constexpr uint8_t CTAM_MINOR_ROUNDS{CTAMDifficultyTriple::CONSENSUS_MINOR_ROUNDS};

struct MockReply {
    evhttp_cmd_type method;
    std::string path;
    std::string body;
    int status{HTTP_OK};
    //! Sleep before answering. Blocks the mock's single event-loop thread, so
    //! every later request queues behind it -- fine for measuring how long one
    //! call takes, wrong for making a call time out (see `drop`).
    std::chrono::milliseconds delay{0};
    //! Record the request and never answer it, so the client hits its own
    //! timeout while the mock stays responsive. `delay` cannot express this:
    //! the sleep stalls the loop, so the client's retries pile up and each one
    //! consumes another queued reply once the loop finally runs again -- the
    //! number of replies eaten then depends on the timeout, the poll backoff
    //! and the machine.
    bool drop{false};
};

struct MockRequest {
    evhttp_cmd_type method;
    std::string path;
    std::string body;
};

class MockCtamServer
{
public:
    explicit MockCtamServer(std::deque<MockReply> replies)
        : m_replies{std::move(replies)}
    {
        m_base = event_base_new();
        if (m_base == nullptr) {
            throw std::runtime_error("failed to create mock CTAM event base");
        }
        m_http = evhttp_new(m_base);
        if (m_http == nullptr) {
            event_base_free(m_base);
            throw std::runtime_error("failed to create mock CTAM HTTP server");
        }
        evhttp_set_gencb(m_http, &MockCtamServer::HandleRequest, this);
        evhttp_bound_socket* bound = evhttp_bind_socket_with_handle(m_http, "127.0.0.1", 0);
        if (bound == nullptr) {
            evhttp_free(m_http);
            event_base_free(m_base);
            throw std::runtime_error("failed to bind mock CTAM HTTP server");
        }

        sockaddr_in addr{};
        socklen_t addr_len{sizeof(addr)};
        if (getsockname(evhttp_bound_socket_get_fd(bound), reinterpret_cast<sockaddr*>(&addr), &addr_len) != 0) {
            evhttp_free(m_http);
            event_base_free(m_base);
            throw std::runtime_error("failed to inspect mock CTAM HTTP port");
        }
        m_port = ntohs(addr.sin_port);
        m_thread = std::thread([this] {
            while (!m_stop.load()) {
                event_base_loop(m_base, EVLOOP_NONBLOCK);
                std::this_thread::sleep_for(std::chrono::milliseconds{1});
            }
        });
    }

    ~MockCtamServer()
    {
        m_stop = true;
        if (m_thread.joinable()) {
            m_thread.join();
        }
        evhttp_free(m_http);
        event_base_free(m_base);
    }

    std::string Url() const { return strprintf("http://127.0.0.1:%u/", m_port); }

    std::vector<MockRequest> Requests() const
    {
        std::lock_guard lock{m_mutex};
        return m_requests;
    }

    bool SawUnexpectedRequest() const
    {
        std::lock_guard lock{m_mutex};
        return m_unexpected;
    }

private:
    static std::string ReadBody(evhttp_request* req)
    {
        evbuffer* input = evhttp_request_get_input_buffer(req);
        const size_t size = input == nullptr ? 0 : evbuffer_get_length(input);
        if (size == 0) {
            return {};
        }
        const char* data = reinterpret_cast<const char*>(evbuffer_pullup(input, size));
        std::string body{data, size};
        evbuffer_drain(input, size);
        return body;
    }

    static void Send(evhttp_request* req, int status, const std::string& body)
    {
        evbuffer* output = evbuffer_new();
        evbuffer_add(output, body.data(), body.size());
        evhttp_add_header(evhttp_request_get_output_headers(req), "Content-Type", "application/json");
        evhttp_send_reply(req, status, "OK", output);
        evbuffer_free(output);
    }

    static void HandleRequest(evhttp_request* req, void* ctx)
    {
        static_cast<MockCtamServer*>(ctx)->HandleRequest(req);
    }

    void HandleRequest(evhttp_request* req)
    {
        const evhttp_cmd_type method = evhttp_request_get_command(req);
        const std::string path{evhttp_request_get_uri(req)};
        const std::string body = ReadBody(req);

        MockReply reply;
        {
            std::lock_guard lock{m_mutex};
            m_requests.push_back({method, path, body});
            if (m_replies.empty()) {
                m_unexpected = true;
                reply = {method, path, R"({"error":"unexpected request"})", HTTP_INTERNAL};
            } else {
                reply = std::move(m_replies.front());
                m_replies.pop_front();
                if (reply.method != method || reply.path != path) {
                    m_unexpected = true;
                }
            }
        }
        if (reply.drop) {
            // Leave the request unanswered. libevent frees it with the
            // connection once the client gives up and disconnects.
            return;
        }
        if (reply.delay > std::chrono::milliseconds{0}) {
            std::this_thread::sleep_for(reply.delay);
        }
        Send(req, reply.status, reply.body);
    }

    event_base* m_base{nullptr};
    evhttp* m_http{nullptr};
    uint16_t m_port{0};
    std::thread m_thread;
    std::atomic<bool> m_stop{false};

    mutable std::mutex m_mutex;
    std::deque<MockReply> m_replies;
    std::vector<MockRequest> m_requests;
    bool m_unexpected{false};
};

//! A stand-in chained trunk identity for a fixture modelling a trunk that has
//! **committed** something.
//!
//! Deliberately not S0: a machine with history never reports it, and a fixture
//! that did would make IsCtamInitialState() answer true for a trunk sitting at
//! a real height -- a state no CTAM server can be in. Derived from the height
//! so consecutive checkpoints differ, which is what lets a test assert that the
//! trunk moved.
std::string CommittedTrunkHashJson(uint64_t bng_height)
{
    return strprintf("%064x", 0xC0FFEE0000ULL + bng_height);
}

std::string StatusJson(uint64_t bng_height = 0, std::string bng_block_hash = uint256::ONE.ToString(), uint32_t context_size = CTAM_CONTEXT_SIZE)
{
    return strprintf(R"({"ctam_version":"0.7.0","status":"running","context_size":%u,"backing_context_size":%u,"required_backing_context_size":%u,"trunk_hash":"%s","bng_height":%u,"bng_block_hash":"%s","branch_count":0,"rewind_depth":0,"rewind_usable_depth":0,"rewind_oldest_height":null,"rewind_oldest_block_hash":null,"rewind_oldest_context_size":null,"pending_context_resizes":0,"min_context_size":27,"resize_mode":"synchronous-blocking","resize_seed_blob_sha256":"b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1","seed_empty_trunk":false,"resize_seed_blob_size_bytes":16777216,"persisted_height":%u,"persisted_block_hash":"%s","state_in_sync":true})",
                     context_size, context_size, context_size, CommittedTrunkHashJson(bng_height),
                     bng_height, bng_block_hash, bng_height, bng_block_hash);
}

std::string StatusJsonWithRewind(uint64_t bng_height, const uint256& bng_block_hash,
                                 uint32_t context_size, uint64_t rewind_usable_depth,
                                 uint64_t rewind_oldest_height, const uint256& rewind_oldest_hash,
                                 uint32_t rewind_oldest_context_size)
{
    return strprintf(R"({"ctam_version":"0.7.0","status":"running","context_size":%u,"backing_context_size":%u,"required_backing_context_size":%u,"trunk_hash":"%s","bng_height":%u,"bng_block_hash":"%s","branch_count":0,"rewind_depth":%u,"rewind_usable_depth":%u,"rewind_oldest_height":%u,"rewind_oldest_block_hash":"%s","rewind_oldest_context_size":%u,"pending_context_resizes":0,"min_context_size":27,"resize_mode":"synchronous-blocking","resize_seed_blob_sha256":"b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1","seed_empty_trunk":false,"resize_seed_blob_size_bytes":16777216,"persisted_height":%u,"persisted_block_hash":"%s","state_in_sync":true})",
                     context_size, context_size, context_size, CommittedTrunkHashJson(bng_height),
                     bng_height, bng_block_hash.ToString(),
                     rewind_usable_depth, rewind_usable_depth, rewind_oldest_height,
                     rewind_oldest_hash.ToString(), rewind_oldest_context_size,
                     bng_height, bng_block_hash.ToString());
}

std::string StatusJsonWithoutBngMetadata()
{
    return strprintf(R"({"ctam_version":"0.7.0","status":"running","context_size":%u,"backing_context_size":%u,"required_backing_context_size":%u,"trunk_hash":"c5a1b4c390b9a2a4ea261c1f77e236fea035c7cb5ac5cd57323891fb84dc0ad9","bng_height":null,"bng_block_hash":null,"branch_count":0,"rewind_depth":0,"rewind_usable_depth":0,"rewind_oldest_height":null,"rewind_oldest_block_hash":null,"rewind_oldest_context_size":null,"pending_context_resizes":0,"min_context_size":27,"resize_mode":"synchronous-blocking","resize_seed_blob_sha256":"b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1","seed_empty_trunk":false,"resize_seed_blob_size_bytes":16777216,"persisted_height":null,"persisted_block_hash":null,"state_in_sync":true})",
                     CTAM_CONTEXT_SIZE, CTAM_CONTEXT_SIZE, CTAM_CONTEXT_SIZE);
}

std::string StatusJsonOutOfSync()
{
    std::string status{StatusJsonWithoutBngMetadata()};
    const std::string healthy{R"("state_in_sync":true)"};
    const auto position{status.find(healthy)};
    if (position == std::string::npos) throw std::runtime_error("mock status lacks state_in_sync");
    status.replace(position, healthy.size(), R"("state_in_sync":false)");
    return status;
}

std::string StatusJsonWithoutHeight()
{
    return strprintf(R"({"ctam_version":"0.7.0","status":"running","context_size":%u,"backing_context_size":%u,"required_backing_context_size":%u,"trunk_hash":"c5a1b4c390b9a2a4ea261c1f77e236fea035c7cb5ac5cd57323891fb84dc0ad9","bng_block_hash":"%s","branch_count":0,"rewind_depth":0,"rewind_usable_depth":0,"rewind_oldest_height":null,"rewind_oldest_block_hash":null,"rewind_oldest_context_size":null,"pending_context_resizes":0,"min_context_size":27,"resize_mode":"synchronous-blocking","resize_seed_blob_sha256":"b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1","seed_empty_trunk":false,"resize_seed_blob_size_bytes":16777216,"persisted_height":null,"persisted_block_hash":null,"state_in_sync":true})",
                     CTAM_CONTEXT_SIZE, CTAM_CONTEXT_SIZE, CTAM_CONTEXT_SIZE, uint256::ONE.ToString());
}

std::string StatusJsonWithoutBlockHash()
{
    return strprintf(R"({"ctam_version":"0.7.0","status":"running","context_size":%u,"backing_context_size":%u,"required_backing_context_size":%u,"trunk_hash":"c5a1b4c390b9a2a4ea261c1f77e236fea035c7cb5ac5cd57323891fb84dc0ad9","bng_height":0,"branch_count":0,"rewind_depth":0,"rewind_usable_depth":0,"rewind_oldest_height":null,"rewind_oldest_block_hash":null,"rewind_oldest_context_size":null,"pending_context_resizes":0,"min_context_size":27,"resize_mode":"synchronous-blocking","resize_seed_blob_sha256":"b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1","seed_empty_trunk":false,"resize_seed_blob_size_bytes":16777216,"persisted_height":0,"persisted_block_hash":null,"state_in_sync":true})",
                     CTAM_CONTEXT_SIZE, CTAM_CONTEXT_SIZE, CTAM_CONTEXT_SIZE);
}

std::string JobJson(std::string status, bool found, uint64_t branch_key, bool branch_kept, std::string winning_nonce, uint64_t attempts)
{
    const std::string digest = found ? R"("0102030405060708090001020304050607080900010203040506070809000102")" : "null";
    return strprintf(
        R"({"job_id":"1","status":"%s","found":%s,"digest_hex":%s,"winning_nonce":%s,"attempts":%u,"nonce_start":0,"nonce_end":99,"nonce_offset":%u,"branch_key":%u,"branch_kept":%s,"energy_difficulty":%u,"context_size_difficulty":%u,"injection_rounds_difficulty":%u,"rounds":64,"error":null})",
        status,
        found ? "true" : "false",
        digest,
        winning_nonce,
        attempts,
        BNG_HEADER_V2_NONCE_OFFSET,
        branch_key,
        branch_kept ? "true" : "false",
        EASY_ENERGY_DIFFICULTY,
        CTAM_CONTEXT_SIZE,
        CTAM_MINOR_ROUNDS);
}

std::string CtaJson(uint64_t branch_key)
{
    return strprintf(
        R"({"digest_hex":"0102030405060708090001020304050607080900010203040506070809000102","branch_key":%u,"branch_kept":true,"injection_rounds_difficulty":16,"rounds":64})",
        branch_key);
}

CBlockHeader Header()
{
    CBlockHeader header;
    header.nVersion = 4;
    header.hashPrevBlock = uint256::ONE;
    header.hashMerkleRoot = uint256::ONE;
    header.nTime = 1'700'000'000;
    header.nBits = EASY_ENERGY_DIFFICULTY;
    header.nMajorWorkCtxSize = CTAM_CONTEXT_SIZE;
    header.nMinorWorkRounds = CTAM_MINOR_ROUNDS;
    header.nNonce = 0;
    return header;
}

void ConfigureArgs(ArgsManager& args, const MockCtamServer& server)
{
    args.ForceSetArg("-ctamresturl", server.Url());
    args.ForceSetArg("-ctamtimeoutms", "5000");
}

UniValue ParseBody(const std::string& body)
{
    UniValue value;
    BOOST_REQUIRE(value.read(body));
    BOOST_REQUIRE(value.isObject());
    return value;
}

bool HasBranchCommitRequest(const std::vector<MockRequest>& requests)
{
    for (const auto& request : requests) {
        if (request.method == EVHTTP_REQ_POST && request.path.find("/branches/") == 0) {
            return true;
        }
    }
    return false;
}

bool HasVerificationForbiddenMutation(const std::vector<MockRequest>& requests)
{
    return std::any_of(requests.begin(), requests.end(), [](const MockRequest& request) {
        return request.path == "/admin/context-size" ||
               request.path == "/admin/reset" ||
               request.path.ends_with("/commit");
    });
}

bool HasRequestPath(const std::vector<MockRequest>& requests, const std::string& path)
{
    for (const auto& request : requests) {
        if (request.path == path) {
            return true;
        }
    }
    return false;
}

size_t CountRequestPath(const std::vector<MockRequest>& requests, const std::string& path)
{
    return std::count_if(requests.begin(), requests.end(), [&path](const MockRequest& request) {
        return request.path == path;
    });
}

//! These tests use regtest-difficulty headers (EASY_ENERGY_DIFFICULTY), and the
//! proof check now enforces powLimit through CheckProofOfWork. The suite fixture
//! is mainnet, whose powLimit such a target exceeds, so name the chain the
//! headers actually belong to rather than the one the fixture happens to set up.
const Consensus::Params& RegtestConsensus()
{
    static const std::unique_ptr<const CChainParams> params{
        CreateChainParams(ArgsManager{}, ChainType::REGTEST)};
    return params->GetConsensus();
}

//! Tests build their own headers, so here the header *is* the trusted work
//! requirement. Production verification must never do this — a header off the
//! wire is a claim, which is exactly why GetPowHash takes the expected tuple
//! as a separate argument.
node::CtamPowHashResult VerifyHeaderForTest(const node::CtamMiningBackend& backend,
                                           const CBlockHeader& header,
                                           int expected_parent_height,
                                           const uint256& expected_parent_hash,
                                           uint32_t expected_parent_context_size = 0,
                                           const CBlockIndex* expected_parent_index = nullptr,
                                           const CBlockIndex* active_tip_index = nullptr)
{
    const WorkRequirements expected{
        .nBits = header.nBits,
        .nMajorWorkCtxSize = header.nMajorWorkCtxSize,
        .nMinorWorkRounds = header.nMinorWorkRounds,
    };
    return backend.GetPowHash(header, expected,
                              {.height = expected_parent_height,
                               .hash = expected_parent_hash,
                               .context_size = expected_parent_context_size,
                               .index = expected_parent_index,
                               .active_tip = active_tip_index},
                              RegtestConsensus());
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(ctam_miner_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(options_difficulty_and_header_work)
{
    ArgsManager args;
    args.ForceSetArg("-ctamresturl", "http://127.0.0.1:18080/base/");
    args.ForceSetArg("-ctamtimeoutms", "1234");

    const auto options = node::GetCtamMiningOptions(args);
    BOOST_CHECK_EQUAL(options.client_options.base_url, "http://127.0.0.1:18080/base/");
    BOOST_CHECK_EQUAL(options.client_options.timeout_ms, 1234);

    const CBlockHeader header = Header();
    const auto difficulty = node::BuildCtamDifficulty(header);
    BOOST_CHECK_EQUAL(difficulty.energy_difficulty, header.nBits);
    BOOST_CHECK_EQUAL(difficulty.major_ctam_difficulty_context_size, CTAM_CONTEXT_SIZE);
    BOOST_CHECK_EQUAL(difficulty.minor_ctam_difficulty_rounds, CTAM_MINOR_ROUNDS);

    const auto work = node::CtamMiningBackend{args}.BuildHeaderWork(header);
    BOOST_CHECK_EQUAL(work.work_bytes.size(), BNG_HEADER_V2_SIZE);
    BOOST_CHECK_EQUAL(work.nonce_offset, BNG_HEADER_V2_NONCE_OFFSET);
}

BOOST_AUTO_TEST_CASE(genesis_pow_hash_uses_ctam_zero_state)
{
    static constexpr std::string_view DIGEST{
        "0102030405060708090001020304050607080900010203040506070809000102"};
    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status", StatusJsonWithoutBngMetadata()},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256",
         strprintf(R"({"digest_hex":"%s","branch_key":0,"branch_kept":false,"injection_rounds_difficulty":16,"rounds":64})", DIGEST)},
    }};

    CBlockHeader genesis{Header()};
    genesis.hashPrevBlock.SetNull();
    genesis.nHeight = 0;
    ArgsManager args;
    ConfigureArgs(args, server);

    const uint256 derived{node::CtamMiningBackend{args}.GetGenesisPowHash(genesis)};
    BOOST_CHECK_EQUAL(derived, uint256{ParseHex(DIGEST)});

    const auto requests{server.Requests()};
    BOOST_REQUIRE_EQUAL(requests.size(), 2U);
    BOOST_CHECK_EQUAL(requests[0].path, "/status");
    BOOST_CHECK_EQUAL(requests[1].path, "/crypto/cta_sha256");
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

//! CTAM 0.5.1 byte-order fix. A proof-of-work digest is a little-endian 256-bit
//! integer, exactly as Bitcoin Core reads a block hash. The two vectors below are
//! chosen so the two readings disagree, so reverting to the old big-endian
//! comparison flips both assertions instead of passing quietly. The daemon pins
//! the same rule in its rest_mining.rs / rest_crypto_mine_csha256.rs tests; the
//! two sides must never diverge.
BOOST_AUTO_TEST_CASE(digest_meets_target_reads_the_digest_little_endian)
{
    constexpr unsigned int bits{0x1d00ffff}; // target = 0xffff * 256^26

    // Only byte 0 is set: negligible little-endian, enormous big-endian.
    std::array<unsigned char, CtamRestClient::OUTPUT_SIZE> low_byte_set{};
    low_byte_set[0] = 0xff;
    BOOST_CHECK(node::DigestMeetsTarget(low_byte_set, bits));

    // The mirror image, which must be rejected.
    std::array<unsigned char, CtamRestClient::OUTPUT_SIZE> high_byte_set{};
    high_byte_set[31] = 0xff;
    BOOST_CHECK(!node::DigestMeetsTarget(high_byte_set, bits));

    // Parity with Core's own comparator on both vectors is the point of the fix.
    const Consensus::Params& consensus{Params().GetConsensus()};
    BOOST_CHECK_EQUAL(node::DigestMeetsTarget(low_byte_set, bits),
                      CheckProofOfWork(uint256{low_byte_set}, bits, consensus));
    BOOST_CHECK_EQUAL(node::DigestMeetsTarget(high_byte_set, bits),
                      CheckProofOfWork(uint256{high_byte_set}, bits, consensus));

    // Boundary: a digest equal to the target passes, one above it does not.
    std::array<unsigned char, CtamRestClient::OUTPUT_SIZE> exactly_target{};
    exactly_target[26] = 0xff;
    exactly_target[27] = 0xff;
    BOOST_CHECK(node::DigestMeetsTarget(exactly_target, bits));

    std::array<unsigned char, CtamRestClient::OUTPUT_SIZE> above_target{exactly_target};
    above_target[28] = 0x01;
    BOOST_CHECK(!node::DigestMeetsTarget(above_target, bits));
}

BOOST_AUTO_TEST_CASE(digest_meets_target_rejects_unusable_compact_targets)
{
    const std::array<unsigned char, CtamRestClient::OUTPUT_SIZE> digest{};
    // Zero mantissa, negative sign bit, and an exponent that overflows 256 bits.
    BOOST_CHECK_THROW(node::DigestMeetsTarget(digest, 0), std::runtime_error);
    BOOST_CHECK_THROW(node::DigestMeetsTarget(digest, 0x1d80ffff), std::runtime_error);
    BOOST_CHECK_THROW(node::DigestMeetsTarget(digest, 0x2300ffff), std::runtime_error);
}

BOOST_AUTO_TEST_CASE(client_0_5_status_branch_and_problem_surfaces)
{
    const std::string tip_hash{uint256::ONE.ToString()};
    const std::string status_json{strprintf(
        R"({"ctam_version":"0.7.0","status":"running","context_size":28,"backing_context_size":29,"required_backing_context_size":29,"trunk_hash":"7d2b8f1c4e6a09b35d8c1f0a2e7b46d9c035a81e6f2d47b90c1a5e836d40f7b2","bng_height":103,"bng_block_hash":"%s","branch_count":1,"rewind_depth":4,"rewind_usable_depth":3,"rewind_oldest_height":100,"rewind_oldest_block_hash":"%s","rewind_oldest_context_size":27,"pending_context_resizes":1,"min_context_size":27,"resize_mode":"synchronous-blocking","resize_seed_blob_sha256":"b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1","seed_empty_trunk":false,"resize_seed_blob_size_bytes":16777216,"persisted_height":102,"persisted_block_hash":"%s","state_in_sync":false})",
        tip_hash, tip_hash, tip_hash)};
    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status", status_json},
        {EVHTTP_REQ_POST, "/branches", R"({"new_branch_key":7})"},
        {EVHTTP_REQ_GET, "/branches", R"({"branches":[{"key":7,"name":null,"parent_trunk_hash":"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855","context_size":28,"orphan":false,"cxor_count":0,"overlay_entries":0,"last_ctx_seed":null,"rewind":null}]})"},
        {EVHTTP_REQ_GET, "/branches/7", R"({"key":7,"name":"rewound-tip","parent_trunk_hash":"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855","context_size":27,"orphan":false,"cxor_count":0,"overlay_entries":42,"last_ctx_seed":1670,"rewind":{"tip_height":103,"back_to_height":100,"num_of_commits":3}})"},
        {EVHTTP_REQ_POST, "/branches/7/clone", R"({"new_branch_key":8})"},
        {EVHTTP_REQ_DELETE, "/branches/8", R"({"status":"deleted","branch_key":8})"},
        {EVHTTP_REQ_DELETE, "/branches", R"({"status":"deleted","deleted":1})"},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256", R"({"digest_hex":"0102030405060708090001020304050607080900010203040506070809000102","branch_key":9,"branch_kept":true,"injection_rounds_difficulty":16,"rounds":64})"},
        {EVHTTP_REQ_POST, "/branches/9/commit", R"({"type":"about:blank","title":"Conflict","status":409,"code":"mining-job-running","detail":"a mining job is active"})", 409},
    }};
    CtamRestClient client{CTAMClientOptions{.base_url = server.Url(), .timeout_ms = 5000}};

    const auto status{client.Status()};
    BOOST_CHECK_EQUAL(status.ctam_version, "0.7.0");
    BOOST_CHECK_EQUAL(status.context_size, 28U);
    BOOST_CHECK_EQUAL(status.backing_context_size, 29U);
    BOOST_CHECK_EQUAL(status.required_backing_context_size, 29U);
    BOOST_CHECK_EQUAL(CtamTrunkHashToHex(status.trunk_hash), "7d2b8f1c4e6a09b35d8c1f0a2e7b46d9c035a81e6f2d47b90c1a5e836d40f7b2");
    BOOST_REQUIRE(status.rewind_oldest_height);
    BOOST_CHECK_EQUAL(*status.rewind_oldest_height, 100U);
    BOOST_REQUIRE(status.rewind_oldest_context_size);
    BOOST_CHECK_EQUAL(*status.rewind_oldest_context_size, 27U);
    BOOST_CHECK_EQUAL(status.rewind_usable_depth, 3U);
    BOOST_CHECK_EQUAL(status.pending_context_resizes, 1U);
    BOOST_CHECK_EQUAL(status.min_context_size, 27U);
    BOOST_CHECK_EQUAL(status.resize_mode, "synchronous-blocking");
    BOOST_CHECK_EQUAL(status.resize_seed_blob_size_bytes, 16777216U);
    BOOST_CHECK(!status.state_in_sync);

    BOOST_CHECK_EQUAL(client.CreateBranch(103, tip_hash), 7U);
    const auto branches{client.ListBranches()};
    BOOST_REQUIRE_EQUAL(branches.size(), 1U);
    BOOST_CHECK_EQUAL(CtamTrunkHashToHex(branches[0].parent_trunk_hash), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    BOOST_CHECK(!branches[0].rewound);
    const auto branch{client.GetBranch(7)};
    BOOST_CHECK_EQUAL(branch.context_size, 27U);
    BOOST_CHECK(branch.rewound);
    BOOST_REQUIRE(branch.last_ctx_seed);
    BOOST_CHECK_EQUAL(*branch.last_ctx_seed, 1670U);
    BOOST_CHECK_EQUAL(client.CloneBranch(7, "clone"), 8U);
    BOOST_CHECK_EQUAL(client.DeleteBranch(8).status, "deleted");
    BOOST_CHECK_EQUAL(client.DeleteBranches().deleted, 1U);

    const CTAMDifficultyTriple difficulty{
        .energy_difficulty = EASY_ENERGY_DIFFICULTY,
        .major_ctam_difficulty_context_size = CTAM_CONTEXT_SIZE,
        .minor_ctam_difficulty_rounds = CTAM_MINOR_ROUNDS,
    };
    const std::array<unsigned char, 1> message{0x42};
    const auto hash_result{client.PostCtaSha256Message(message, difficulty, /*keep_branch=*/true,
                                                       /*clone_from=*/7, /*expected_trunk_height=*/103, tip_hash)};
    BOOST_CHECK(hash_result.branch_kept);
    BOOST_CHECK_EQUAL(hash_result.branch_key, 9U);

    try {
        client.CommitBranch(9);
        BOOST_FAIL("CTAM problem response did not throw");
    } catch (const CtamRestError& e) {
        BOOST_CHECK_EQUAL(e.HttpStatus(), 409);
        BOOST_CHECK_EQUAL(e.ProblemCode(), "mining-job-running");
        BOOST_CHECK(e.IsProblem("mining-job-running"));
    }

    const auto requests{server.Requests()};
    BOOST_REQUIRE_EQUAL(requests.size(), 9U);
    const UniValue create_body{ParseBody(requests[1].body)};
    BOOST_CHECK_EQUAL(create_body["expect_height"].getInt<uint64_t>(), 103U);
    BOOST_CHECK_EQUAL(create_body["expect_block_hash"].get_str(), tip_hash);
    const UniValue clone_body{ParseBody(requests[4].body)};
    BOOST_CHECK_EQUAL(clone_body["name"].get_str(), "clone");
    const UniValue hash_body{ParseBody(requests[7].body)};
    BOOST_CHECK_EQUAL(hash_body["clone_from"].getInt<uint64_t>(), 7U);
    BOOST_CHECK_EQUAL(hash_body["expect_height"].getInt<uint64_t>(), 103U);
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(client_0_5_rewind_is_create_rewind_pure_pop)
{
    const std::string tip_hash{uint256::ONE.ToString()};
    const std::string target_hash{"0000000000000000000000000000000000000000000000000000000000000002"};
    MockCtamServer server{{
        {EVHTTP_REQ_POST, "/branches", R"({"new_branch_key":12})"},
        {EVHTTP_REQ_POST, "/branches/12/rewind",
         strprintf(R"({"status":"rewound","branch_key":12,"tip_height":103,"tip_block_hash":"%s","back_to_height":100,"back_to_block_hash":"%s","num_of_commits":3,"overlay_entries":4211,"ctx_seed":1670,"context_size":27,"rewind_depth":16})",
                   tip_hash, target_hash)},
        {EVHTTP_REQ_POST, "/branches/12/commit", R"({"status":"committed"})"},
        {EVHTTP_REQ_GET, "/status", StatusJson(100, target_hash)},
    }};
    CtamRestClient client{CTAMClientOptions{.base_url = server.Url(), .timeout_ms = 5000}};

    const auto rewind{client.Rewind(/*tip_height=*/103, tip_hash, /*tip_context_size=*/28,
                                    /*back_to_height=*/100, target_hash, /*back_to_context_size=*/27,
                                    /*num_of_commits=*/3)};
    BOOST_CHECK_EQUAL(rewind.status, "rewound");
    BOOST_CHECK_EQUAL(rewind.branch_key, 12U);
    BOOST_CHECK_EQUAL(rewind.overlay_entries, 4211U);
    BOOST_CHECK_EQUAL(rewind.context_size, 27U);
    BOOST_CHECK_EQUAL(rewind.rewind_depth, 16U);

    const auto requests{server.Requests()};
    BOOST_REQUIRE_EQUAL(requests.size(), 4U);
    const UniValue create_body{ParseBody(requests[0].body)};
    BOOST_CHECK_EQUAL(create_body["expect_height"].getInt<uint64_t>(), 103U);
    BOOST_CHECK_EQUAL(create_body["expect_block_hash"].get_str(), tip_hash);
    const UniValue rewind_body{ParseBody(requests[1].body)};
    BOOST_CHECK_EQUAL(rewind_body["tip_context_size"].getInt<uint32_t>(), 28U);
    BOOST_CHECK_EQUAL(rewind_body["back_to_context_size"].getInt<uint32_t>(), 27U);
    BOOST_CHECK_EQUAL(rewind_body["num_of_commits"].getInt<uint64_t>(), 3U);
    BOOST_CHECK_EQUAL(requests[2].body, "{}");
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(client_rewind_infers_folded_fast_forward_depth)
{
    const std::string tip_hash{uint256::ONE.ToString()};
    const std::string target_hash{"0000000000000000000000000000000000000000000000000000000000000002"};
    MockCtamServer server{{
        {EVHTTP_REQ_POST, "/branches", R"({"new_branch_key":12})"},
        {EVHTTP_REQ_POST, "/branches/12/rewind",
         strprintf(R"({"status":"rewound","branch_key":12,"tip_height":17,"tip_block_hash":"%s","back_to_height":1,"back_to_block_hash":"%s","num_of_commits":16,"overlay_entries":4211,"ctx_seed":1670,"context_size":27,"rewind_depth":1})",
                   tip_hash, target_hash)},
        {EVHTTP_REQ_POST, "/branches/12/commit", R"({"status":"committed"})"},
        {EVHTTP_REQ_GET, "/status", StatusJson(1, target_hash)},
    }};
    CtamRestClient client{CTAMClientOptions{.base_url = server.Url(), .timeout_ms = 5000}};

    const auto rewind{client.Rewind(
        /*tip_height=*/17, tip_hash, /*tip_context_size=*/27,
        /*back_to_height=*/1, target_hash, /*back_to_context_size=*/27)};
    BOOST_CHECK_EQUAL(rewind.num_of_commits, 16U);
    BOOST_CHECK_EQUAL(rewind.rewind_depth, 1U);

    const auto requests{server.Requests()};
    BOOST_REQUIRE_EQUAL(requests.size(), 4U);
    const UniValue rewind_body{ParseBody(requests[1].body)};
    BOOST_CHECK(!rewind_body.exists("num_of_commits"));
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(client_0_5_admin_persistence_reset_and_resize_surfaces)
{
    const std::string tip_hash{uint256::ONE.ToString()};
    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/admin/state",
         strprintf(R"({"present":true,"state_path":"/var/lib/ctam","format_version":6,"generation":12,"context_size":27,"trunk_hash":"7d2b8f1c4e6a09b35d8c1f0a2e7b46d9c035a81e6f2d47b90c1a5e836d40f7b2","checkpoint_height":103,"checkpoint_block_hash":"%s","branch_count":0,"rewind_depth":16,"bytes_on_disk":16781312,"modified_unix":1753000000,"in_sync":false,"last_save_error":"disk full"})",
                   tip_hash)},
        {EVHTTP_REQ_POST, "/admin/state/save",
         strprintf(R"({"status":"saved","generation":13,"context_size":27,"trunk_hash":"7d2b8f1c4e6a09b35d8c1f0a2e7b46d9c035a81e6f2d47b90c1a5e836d40f7b2","checkpoint_height":103,"checkpoint_block_hash":"%s","bytes_written":16781312,"fsync":true})",
                   tip_hash)},
        {EVHTTP_REQ_POST, "/admin/state/load",
         strprintf(R"({"status":"loaded","source_path":"/var/lib/ctam/baked","old_context_size":27,"new_context_size":28,"context_size_changed":true,"old_height":100,"new_height":103,"old_block_hash":"%s","new_block_hash":"%s","trunk_hash":"7d2b8f1c4e6a09b35d8c1f0a2e7b46d9c035a81e6f2d47b90c1a5e836d40f7b2","branch_count":0,"rewind_depth":16,"generation":14})",
                   tip_hash, tip_hash)},
        {EVHTTP_REQ_POST, "/admin/reset", R"({"status":"reset","context_size":27,"trunk_hash":"c5a1b4c390b9a2a4ea261c1f77e236fea035c7cb5ac5cd57323891fb84dc0ad9","bng_height":null,"bng_block_hash":null,"branch_count":0,"persisted":true,"state_in_sync":true})"},
        {EVHTTP_REQ_POST, "/admin/context-size", R"({"old":27,"new":28,"old_backing_context_size":29,"new_backing_context_size":29})"},
    }};
    CtamRestClient client{CTAMClientOptions{.base_url = server.Url(), .timeout_ms = 5000}};

    const auto state{client.AdminState()};
    BOOST_CHECK(state.present);
    BOOST_REQUIRE(state.generation);
    BOOST_CHECK_EQUAL(*state.generation, 12U);
    BOOST_REQUIRE(state.trunk_hash);
    BOOST_CHECK_EQUAL(CtamTrunkHashToHex(*state.trunk_hash), "7d2b8f1c4e6a09b35d8c1f0a2e7b46d9c035a81e6f2d47b90c1a5e836d40f7b2");
    BOOST_REQUIRE(state.last_save_error);
    BOOST_CHECK_EQUAL(*state.last_save_error, "disk full");
    BOOST_CHECK(!state.in_sync);

    const auto saved{client.AdminSaveState()};
    BOOST_CHECK_EQUAL(saved.status, "saved");
    BOOST_CHECK_EQUAL(saved.generation, 13U);
    BOOST_CHECK_EQUAL(CtamTrunkHashToHex(saved.trunk_hash), "7d2b8f1c4e6a09b35d8c1f0a2e7b46d9c035a81e6f2d47b90c1a5e836d40f7b2");

    const auto loaded{client.AdminLoadState("/var/lib/ctam/baked", 103, tip_hash, /*force=*/true)};
    BOOST_CHECK_EQUAL(loaded.status, "loaded");
    BOOST_CHECK(loaded.context_size_changed);
    BOOST_CHECK_EQUAL(loaded.new_context_size, 28U);
    BOOST_CHECK_EQUAL(CtamTrunkHashToHex(loaded.trunk_hash), "7d2b8f1c4e6a09b35d8c1f0a2e7b46d9c035a81e6f2d47b90c1a5e836d40f7b2");

    const auto reset{client.AdminReset(CTAM_CONTEXT_SIZE, /*persist=*/true)};
    BOOST_CHECK_EQUAL(reset.status, "reset");
    BOOST_CHECK(reset.persisted);
    BOOST_CHECK(reset.state_in_sync);
    const auto resized{client.AdminResizeContext(28)};
    BOOST_CHECK_EQUAL(resized.old_context_size, 27U);
    BOOST_CHECK_EQUAL(resized.new_context_size, 28U);
    BOOST_CHECK_EQUAL(resized.old_backing_context_size, 29U);
    BOOST_CHECK_EQUAL(resized.new_backing_context_size, 29U);

    BOOST_CHECK_THROW(
        client.AdminLoadState("/var/lib/ctam/baked", 103, std::nullopt, /*force=*/true),
        std::runtime_error);
    BOOST_CHECK_THROW(
        client.AdminLoadState("/var/lib/ctam/baked", std::nullopt, tip_hash, /*force=*/true),
        std::runtime_error);

    const auto requests{server.Requests()};
    BOOST_REQUIRE_EQUAL(requests.size(), 5U);
    const UniValue save_body{ParseBody(requests[1].body)};
    BOOST_CHECK(save_body["fsync"].get_bool());
    const UniValue load_body{ParseBody(requests[2].body)};
    BOOST_CHECK_EQUAL(load_body["path"].get_str(), "/var/lib/ctam/baked");
    BOOST_CHECK_EQUAL(load_body["expect_height"].getInt<uint64_t>(), 103U);
    BOOST_CHECK(load_body["force"].get_bool());
    const UniValue reset_body{ParseBody(requests[3].body)};
    BOOST_CHECK(reset_body["bng_height"].isNull());
    BOOST_CHECK(reset_body["bng_block_hash"].isNull());
    BOOST_CHECK(reset_body["persist"].get_bool());
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(replay_fast_forward_segments_at_epoch_runway_and_tip_tail)
{
    const std::string hash{uint256::ONE.ToString()};
    std::deque<MockReply> replies;
    replies.push_back({EVHTTP_REQ_GET, "/status", StatusJson(0, hash, 27)});

    uint64_t next_branch_key{100};
    const auto append_segment = [&](uint64_t first_height, uint64_t last_height,
                                    uint32_t context_size, bool resize) {
        if (resize) {
            replies.push_back({
                EVHTTP_REQ_POST,
                "/admin/context-size",
                R"({"old":27,"new":28,"old_backing_context_size":27,"new_backing_context_size":28})",
            });
        }

        uint64_t previous_branch_key{0};
        for (uint64_t height{first_height}; height <= last_height; ++height) {
            const uint64_t branch_key{next_branch_key++};
            replies.push_back({EVHTTP_REQ_POST, "/crypto/cta_sha256", CtaJson(branch_key)});
            if (previous_branch_key != 0) {
                replies.push_back({
                    EVHTTP_REQ_DELETE,
                    strprintf("/branches/%u", previous_branch_key),
                    strprintf(R"({"status":"deleted","branch_key":%u})", previous_branch_key),
                });
            }
            previous_branch_key = branch_key;
        }
        replies.push_back({
            EVHTTP_REQ_POST,
            strprintf("/branches/%u/commit", previous_branch_key),
            R"({"status":"committed"})",
        });
        replies.push_back({
            EVHTTP_REQ_GET,
            "/status",
            StatusJson(last_height, hash, context_size),
        });
    };

    // The first checkpoint is the 16-block cap. Height 20 is an epoch
    // boundary whose context is carried unchanged, and height 26 is a resize
    // boundary. The final 16 blocks are deliberately committed one-by-one.
    append_segment(1, 16, 27, /*resize=*/false);
    append_segment(17, 19, 27, /*resize=*/false);
    append_segment(20, 25, 27, /*resize=*/false);
    append_segment(26, 34, 28, /*resize=*/true);
    for (uint64_t height{35}; height <= 50; ++height) {
        append_segment(height, height, 28, /*resize=*/false);
    }

    MockCtamServer server{std::move(replies)};
    CtamRestClient client{CTAMClientOptions{.base_url = server.Url(), .timeout_ms = 5000}};

    std::vector<std::array<unsigned char, 1>> work(50);
    std::vector<CtamRestClient::CtamReplayStep> run;
    run.reserve(work.size());
    for (size_t i{0}; i < work.size(); ++i) {
        const uint64_t height{i + 1};
        work[i][0] = static_cast<unsigned char>(height);
        run.push_back({
            .work_bytes = work[i],
            .difficulty = {
                .energy_difficulty = EASY_ENERGY_DIFFICULTY,
                .major_ctam_difficulty_context_size = height < 26 ? 27U : 28U,
                .minor_ctam_difficulty_rounds = CTAM_MINOR_ROUNDS,
            },
            .bng_height = height,
            .bng_block_hash = hash,
            .starts_new_epoch = height == 20 || height == 26,
        });
    }

    const auto status{client.ReplayAndCommitRun(run)};
    BOOST_REQUIRE(status.bng_height);
    BOOST_CHECK_EQUAL(*status.bng_height, 50U);
    BOOST_CHECK_EQUAL(status.context_size, 28U);
    BOOST_CHECK_EQUAL(status.pending_context_resizes, 0U);

    const std::vector<uint64_t> expected_checkpoints{
        16, 19, 25, 34,
        35, 36, 37, 38, 39, 40, 41, 42,
        43, 44, 45, 46, 47, 48, 49, 50,
    };
    std::vector<uint64_t> checkpoints;
    size_t cloned_replays{0};
    size_t branch_deletes{0};
    size_t resize_requests{0};
    for (const auto& request : server.Requests()) {
        if (request.path == "/crypto/cta_sha256") {
            const UniValue body{ParseBody(request.body)};
            cloned_replays += body.exists("clone_from");
        } else if (request.method == EVHTTP_REQ_DELETE && request.path.starts_with("/branches/")) {
            ++branch_deletes;
        } else if (request.path.ends_with("/commit")) {
            checkpoints.push_back(ParseBody(request.body)["bng_height"].getInt<uint64_t>());
        } else if (request.path == "/admin/context-size") {
            ++resize_requests;
        }
    }
    BOOST_CHECK_EQUAL_COLLECTIONS(checkpoints.begin(), checkpoints.end(),
                                  expected_checkpoints.begin(), expected_checkpoints.end());
    BOOST_CHECK_EQUAL(cloned_replays, 30U);
    BOOST_CHECK_EQUAL(branch_deletes, 30U);
    BOOST_CHECK_EQUAL(resize_requests, 1U);
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(replay_applies_shrink_then_regrow_in_checkpoint_order)
{
    const std::string hash{uint256::ONE.ToString()};
    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status", StatusJson(0, hash, 27)},
        {EVHTTP_REQ_POST, "/admin/context-size", R"({"old":27,"new":28,"old_backing_context_size":27,"new_backing_context_size":28})"},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256", CtaJson(41)},
        {EVHTTP_REQ_POST, "/branches/41/commit", R"({"status":"committed"})"},
        {EVHTTP_REQ_GET, "/status", StatusJson(1, hash, 28)},
        {EVHTTP_REQ_POST, "/admin/context-size", R"({"old":28,"new":27,"old_backing_context_size":28,"new_backing_context_size":28})"},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256", CtaJson(42)},
        {EVHTTP_REQ_POST, "/branches/42/commit", R"({"status":"committed"})"},
        {EVHTTP_REQ_GET, "/status", StatusJson(2, hash, 27)},
        {EVHTTP_REQ_POST, "/admin/context-size", R"({"old":27,"new":28,"old_backing_context_size":28,"new_backing_context_size":28})"},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256", CtaJson(43)},
        {EVHTTP_REQ_POST, "/branches/43/commit", R"({"status":"committed"})"},
        {EVHTTP_REQ_GET, "/status", StatusJson(3, hash, 28)},
    }};
    CtamRestClient client{CTAMClientOptions{.base_url = server.Url(), .timeout_ms = 5000}};

    const std::array<unsigned char, 1> work_1{1};
    const std::array<unsigned char, 1> work_2{2};
    const std::array<unsigned char, 1> work_3{3};
    const auto difficulty = [](uint32_t context_size) {
        return CTAMDifficultyTriple{
            .energy_difficulty = EASY_ENERGY_DIFFICULTY,
            .major_ctam_difficulty_context_size = context_size,
            .minor_ctam_difficulty_rounds = CTAM_MINOR_ROUNDS,
        };
    };
    const std::array<CtamRestClient::CtamReplayStep, 3> run{{
        {.work_bytes = work_1, .difficulty = difficulty(28), .bng_height = 1, .bng_block_hash = hash},
        {.work_bytes = work_2, .difficulty = difficulty(27), .bng_height = 2, .bng_block_hash = hash},
        {.work_bytes = work_3, .difficulty = difficulty(28), .bng_height = 3, .bng_block_hash = hash},
    }};

    const auto status{client.ReplayAndCommitRun(run)};
    BOOST_REQUIRE(status.bng_height);
    BOOST_CHECK_EQUAL(*status.bng_height, 3U);
    BOOST_CHECK_EQUAL(status.context_size, 28U);
    BOOST_CHECK_EQUAL(status.pending_context_resizes, 0U);

    const auto requests{server.Requests()};
    BOOST_REQUIRE_EQUAL(requests.size(), 13U);
    for (const auto [request_index, expected_size] :
         std::array<std::pair<size_t, uint32_t>, 3>{{{1, 28}, {5, 27}, {9, 28}}}) {
        BOOST_CHECK_EQUAL(requests[request_index].path, "/admin/context-size");
        BOOST_CHECK_EQUAL(ParseBody(requests[request_index].body)["context_size"].getInt<uint32_t>(), expected_size);
    }
    for (const auto [request_index, expected_height] :
         std::array<std::pair<size_t, uint64_t>, 3>{{{3, 1}, {7, 2}, {11, 3}}}) {
        const UniValue body{ParseBody(requests[request_index].body)};
        BOOST_CHECK_EQUAL(body["bng_height"].getInt<uint64_t>(), expected_height);
        BOOST_CHECK_EQUAL(body["bng_block_hash"].get_str(), hash);
    }
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

//! The hook the full-chain integrity replay hangs its per-header proof check
//! on: every step is seen, with the digest CTAM produced for it, before its
//! segment commits -- and throwing from it aborts the run without leaking the
//! in-flight branch.
BOOST_AUTO_TEST_CASE(replay_observer_sees_every_step_digest_before_its_commit)
{
    const std::string hash{uint256::ONE.ToString()};
    const std::array<unsigned char, 1> work_1{1};
    const std::array<unsigned char, 1> work_2{2};
    const CTAMDifficultyTriple difficulty{
        .energy_difficulty = EASY_ENERGY_DIFFICULTY,
        .major_ctam_difficulty_context_size = CTAM_CONTEXT_SIZE,
        .minor_ctam_difficulty_rounds = CTAM_MINOR_ROUNDS,
    };
    const std::array<CtamRestClient::CtamReplayStep, 2> run{{
        {.work_bytes = work_1, .difficulty = difficulty, .bng_height = 1, .bng_block_hash = hash},
        {.work_bytes = work_2, .difficulty = difficulty, .bng_height = 2, .bng_block_hash = hash},
    }};

    {
        MockCtamServer server{{
            {EVHTTP_REQ_GET, "/status", StatusJson(0, hash, CTAM_CONTEXT_SIZE)},
            {EVHTTP_REQ_POST, "/crypto/cta_sha256", CtaJson(41)},
            {EVHTTP_REQ_POST, "/branches/41/commit", R"({"status":"committed"})"},
            {EVHTTP_REQ_GET, "/status", StatusJson(1, hash, CTAM_CONTEXT_SIZE)},
            {EVHTTP_REQ_POST, "/crypto/cta_sha256", CtaJson(42)},
            {EVHTTP_REQ_POST, "/branches/42/commit", R"({"status":"committed"})"},
            {EVHTTP_REQ_GET, "/status", StatusJson(2, hash, CTAM_CONTEXT_SIZE)},
        }};
        CtamRestClient client{CTAMClientOptions{.base_url = server.Url(), .timeout_ms = 5000}};

        std::vector<std::pair<uint64_t, std::string>> seen;
        client.ReplayAndCommitRun(run, [&](const CtamRestClient::CtamReplayStep& step,
                                           const std::array<unsigned char, CtamRestClient::OUTPUT_SIZE>& digest) {
            seen.emplace_back(step.bng_height, HexStr(digest));
        });
        BOOST_REQUIRE_EQUAL(seen.size(), 2U);
        BOOST_CHECK_EQUAL(seen[0].first, 1U);
        BOOST_CHECK_EQUAL(seen[1].first, 2U);
        BOOST_CHECK_EQUAL(seen[0].second, "0102030405060708090001020304050607080900010203040506070809000102");
        BOOST_CHECK_EQUAL(seen[1].second, seen[0].second);
        BOOST_CHECK(!server.SawUnexpectedRequest());
    }

    {
        MockCtamServer server{{
            {EVHTTP_REQ_GET, "/status", StatusJson(0, hash, CTAM_CONTEXT_SIZE)},
            {EVHTTP_REQ_POST, "/crypto/cta_sha256", CtaJson(41)},
            {EVHTTP_REQ_DELETE, "/branches/41", R"({"status":"deleted","branch_key":41})"},
        }};
        CtamRestClient client{CTAMClientOptions{.base_url = server.Url(), .timeout_ms = 5000}};

        BOOST_CHECK_THROW(
            client.ReplayAndCommitRun(run, [](const CtamRestClient::CtamReplayStep&,
                                              const std::array<unsigned char, CtamRestClient::OUTPUT_SIZE>&) {
                throw std::runtime_error("observer rejected the step");
            }),
            std::runtime_error);

        const auto requests{server.Requests()};
        BOOST_REQUIRE_EQUAL(requests.size(), 3U);
        BOOST_CHECK_EQUAL(requests[2].path, "/branches/41");
        BOOST_CHECK(!server.SawUnexpectedRequest());
    }
}

BOOST_AUTO_TEST_CASE(solve_header_commits_winning_branch)
{
    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status", StatusJsonWithoutBngMetadata()},
        {EVHTTP_REQ_POST, "/mining", JobJson("running", false, 42, false, "null", 0)},
        {EVHTTP_REQ_GET, "/mining/1", JobJson("completed", true, 42, true, "7", 8)},
        {EVHTTP_REQ_GET, "/status", StatusJsonWithoutBngMetadata()},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256", R"({"digest_hex":"0102030405060708090001020304050607080900010203040506070809000102","branch_key":43,"branch_kept":false,"injection_rounds_difficulty":16,"rounds":64})"},
        {EVHTTP_REQ_POST, "/branches/42/commit", R"({"status":"committed"})"},
        {EVHTTP_REQ_GET, "/status", StatusJsonWithoutBngMetadata()},
    }};

    CBlockHeader header = Header();
    uint256 pow_hash;
    uint64_t max_tries{100};
    ArgsManager args;
    ConfigureArgs(args, server);
    BOOST_CHECK(node::CtamMiningBackend{args}.SolveHeader(m_interrupt, header, max_tries, /*expected_trunk_height=*/0, uint256::ONE, &pow_hash));
    BOOST_CHECK_EQUAL(header.nNonce, 7U);
    BOOST_CHECK_EQUAL(max_tries, 92U);

    const auto requests = server.Requests();
    BOOST_REQUIRE_EQUAL(requests.size(), 7U);
    BOOST_CHECK_EQUAL(CountRequestPath(requests, "/status"), 3U);
    BOOST_CHECK_EQUAL(CountRequestPath(requests, "/mining"), 1U);
    BOOST_CHECK_EQUAL(CountRequestPath(requests, "/mining/1"), 1U);
    BOOST_CHECK_EQUAL(CountRequestPath(requests, "/crypto/cta_sha256"), 1U);
    BOOST_CHECK_EQUAL(CountRequestPath(requests, "/branches/42/commit"), 1U);
    BOOST_CHECK_EQUAL(requests[0].path, "/status");
    BOOST_CHECK_EQUAL(requests[1].path, "/mining");
    const UniValue mining_request = ParseBody(requests[1].body);
    BOOST_CHECK_EQUAL(mining_request["nonce_offset"].getInt<int>(), static_cast<int>(BNG_HEADER_V2_NONCE_OFFSET));
    BOOST_CHECK_EQUAL(mining_request["energy_difficulty"].getInt<int>(), static_cast<int>(EASY_ENERGY_DIFFICULTY));
    BOOST_CHECK(!mining_request.exists("energy_difficulty_bits"));
    BOOST_CHECK_EQUAL(mining_request["context_size_difficulty"].getInt<int>(), static_cast<int>(CTAM_CONTEXT_SIZE));
    BOOST_CHECK_EQUAL(mining_request["injection_rounds_difficulty"].getInt<int>(), static_cast<int>(CTAM_MINOR_ROUNDS));
    BOOST_REQUIRE(mining_request["keep_branch"].isBool());
    BOOST_CHECK(mining_request["keep_branch"].get_bool());
    BOOST_CHECK_EQUAL(requests[3].path, "/status");
    BOOST_CHECK_EQUAL(requests[4].path, "/crypto/cta_sha256");
    BOOST_CHECK_EQUAL(requests[5].path, "/branches/42/commit");
    const UniValue commit_request = ParseBody(requests[5].body);
    BOOST_CHECK_EQUAL(commit_request["bng_height"].getInt<int>(), 1);
    BOOST_CHECK_EQUAL(commit_request["bng_block_hash"].get_str(), pow_hash.ToString());
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(solve_header_retries_same_job_after_poll_timeout)
{
    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status", StatusJsonWithoutBngMetadata()},
        {EVHTTP_REQ_POST, "/mining", JobJson("running", false, 42, false, "null", 0)},
        {EVHTTP_REQ_GET, "/mining/1", "", HTTP_OK, std::chrono::milliseconds{0}, /*drop=*/true},
        {EVHTTP_REQ_GET, "/mining/1", JobJson("completed", true, 42, true, "7", 8)},
        {EVHTTP_REQ_GET, "/status", StatusJsonWithoutBngMetadata()},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256", R"({"digest_hex":"0102030405060708090001020304050607080900010203040506070809000102","branch_key":43,"branch_kept":false,"injection_rounds_difficulty":16,"rounds":64})"},
        {EVHTTP_REQ_POST, "/branches/42/commit", R"({"status":"committed"})"},
        {EVHTTP_REQ_GET, "/status", StatusJsonWithoutBngMetadata()},
    }};

    CBlockHeader header = Header();
    uint64_t max_tries{100};
    ArgsManager args;
    ConfigureArgs(args, server);
    // Only the dropped poll above may time out. The mock's event loop is pumped
    // from a thread that sleeps 1ms between non-blocking iterations, so even an
    // immediate reply takes a few milliseconds to come back and a 1ms budget
    // races the very first /status.
    args.ForceSetArg("-ctamtimeoutms", "250");

    BOOST_CHECK(node::CtamMiningBackend{args}.SolveHeader(m_interrupt, header, max_tries, /*expected_trunk_height=*/0, uint256::ONE));
    BOOST_CHECK_EQUAL(header.nNonce, 7U);
    BOOST_CHECK_EQUAL(max_tries, 92U);

    const auto requests = server.Requests();
    BOOST_REQUIRE_EQUAL(requests.size(), 8U);
    BOOST_CHECK_EQUAL(CountRequestPath(requests, "/mining"), 1U);
    BOOST_CHECK_EQUAL(CountRequestPath(requests, "/mining/1"), 2U);
    BOOST_CHECK_EQUAL(CountRequestPath(requests, "/branches/42/commit"), 1U);
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(solve_header_detects_persistence_lag_after_commit)
{
    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status", StatusJsonWithoutBngMetadata()},
        {EVHTTP_REQ_POST, "/mining", JobJson("running", false, 42, false, "null", 0)},
        {EVHTTP_REQ_GET, "/mining/1", JobJson("completed", true, 42, true, "7", 8)},
        {EVHTTP_REQ_GET, "/status", StatusJsonWithoutBngMetadata()},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256", R"({"digest_hex":"0102030405060708090001020304050607080900010203040506070809000102","branch_key":43,"branch_kept":false,"injection_rounds_difficulty":16,"rounds":64})"},
        {EVHTTP_REQ_POST, "/branches/42/commit", R"({"status":"committed"})"},
        {EVHTTP_REQ_GET, "/status", StatusJsonOutOfSync()},
    }};

    CBlockHeader header = Header();
    uint64_t max_tries{100};
    ArgsManager args;
    ConfigureArgs(args, server);
    BOOST_CHECK_THROW(
        node::CtamMiningBackend{args}.SolveHeader(
            m_interrupt, header, max_tries, /*expected_trunk_height=*/0, uint256::ONE),
        std::runtime_error);
    BOOST_CHECK_EQUAL(header.nNonce, 0U);
    BOOST_CHECK(HasRequestPath(server.Requests(), "/branches/42/commit"));
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(solve_header_rejects_unavailable_ctam_server_without_fallback)
{
    std::string unavailable_url;
    {
        MockCtamServer server{{}};
        unavailable_url = server.Url();
    }

    CBlockHeader header = Header();
    uint64_t max_tries{100};
    ArgsManager args;
    args.ForceSetArg("-ctamresturl", unavailable_url);
    args.ForceSetArg("-ctamtimeoutms", "1");
    BOOST_CHECK_THROW(node::CtamMiningBackend{args}.SolveHeader(m_interrupt, header, max_tries, /*expected_trunk_height=*/0, uint256::ONE), std::runtime_error);
    BOOST_CHECK_EQUAL(header.nNonce, 0U);
    BOOST_CHECK_EQUAL(max_tries, 100U);
}

BOOST_AUTO_TEST_CASE(header_work_tuple_precheck_rejects_wrong_context_size)
{
    CBlockHeader header = Header();
    const WorkRequirements wrong_expected{
        .nBits = header.nBits,
        .nMajorWorkCtxSize = static_cast<uint16_t>(header.nMajorWorkCtxSize + 1),
        .nMinorWorkRounds = header.nMinorWorkRounds,
    };
    BOOST_CHECK(!CheckHeaderProofOfWork(header, wrong_expected, RegtestConsensus()));
}

BOOST_AUTO_TEST_CASE(mining_preflight_rejects_stale_ctam_trunk_without_starting_job)
{
    for (const auto& stale_status : {
             StatusJson(/*bng_height=*/1),
             StatusJson(/*bng_height=*/0, /*bng_block_hash=*/uint256::ZERO.ToString()),
             StatusJsonWithoutHeight(),
             StatusJsonWithoutBlockHash(),
         }) {
        MockCtamServer server{{
            {EVHTTP_REQ_GET, "/status", stale_status},
        }};

        CBlockHeader header = Header();
        uint64_t max_tries{100};
        ArgsManager args;
        ConfigureArgs(args, server);
        BOOST_CHECK_THROW(node::CtamMiningBackend{args}.SolveHeader(m_interrupt, header, max_tries, /*expected_trunk_height=*/0, uint256::ONE), std::runtime_error);
        BOOST_CHECK_EQUAL(header.nNonce, 0U);
        BOOST_CHECK_EQUAL(max_tries, 100U);

        const auto requests = server.Requests();
        BOOST_REQUIRE_EQUAL(requests.size(), 1U);
        BOOST_CHECK_EQUAL(requests[0].path, "/status");
        BOOST_CHECK(!HasRequestPath(requests, "/mining"));
        BOOST_CHECK(!HasBranchCommitRequest(requests));
        BOOST_CHECK(!server.SawUnexpectedRequest());
    }
}

BOOST_AUTO_TEST_CASE(stopped_and_exhausted_jobs_do_not_commit)
{
    {
        MockCtamServer server{{
            {EVHTTP_REQ_GET, "/status", StatusJson()},
            {EVHTTP_REQ_POST, "/mining", JobJson("running", false, 42, false, "null", 0)},
            {EVHTTP_REQ_GET, "/mining/1", JobJson("stopped", false, 42, false, "null", 3)},
        }};
        CBlockHeader header = Header();
        uint64_t max_tries{100};
        ArgsManager args;
        ConfigureArgs(args, server);
        BOOST_CHECK(!node::CtamMiningBackend{args}.SolveHeader(m_interrupt, header, max_tries, /*expected_trunk_height=*/0, uint256::ONE));
        BOOST_CHECK_EQUAL(header.nNonce, 0U);
        BOOST_CHECK_EQUAL(max_tries, 97U);
        BOOST_CHECK(!HasBranchCommitRequest(server.Requests()));
        BOOST_CHECK(!server.SawUnexpectedRequest());
    }

    {
        MockCtamServer server{{
            {EVHTTP_REQ_GET, "/status", StatusJson()},
            {EVHTTP_REQ_POST, "/mining", JobJson("running", false, 42, false, "null", 0)},
            {EVHTTP_REQ_GET, "/mining/1", JobJson("completed", false, 42, false, "null", 100)},
        }};
        CBlockHeader header = Header();
        uint64_t max_tries{100};
        ArgsManager args;
        ConfigureArgs(args, server);
        BOOST_CHECK(!node::CtamMiningBackend{args}.SolveHeader(m_interrupt, header, max_tries, /*expected_trunk_height=*/0, uint256::ONE));
        BOOST_CHECK_EQUAL(header.nNonce, 0U);
        BOOST_CHECK_EQUAL(max_tries, 0U);
        BOOST_CHECK(!HasBranchCommitRequest(server.Requests()));
        BOOST_CHECK(!server.SawUnexpectedRequest());
    }
}

BOOST_AUTO_TEST_CASE(tip_change_stops_active_mining_job)
{
    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status", StatusJson()},
        {EVHTTP_REQ_POST, "/mining", JobJson("running", false, 42, false, "null", 0)},
        {EVHTTP_REQ_GET, "/mining/1", JobJson("running", false, 42, false, "null", 1), HTTP_OK, std::chrono::milliseconds{50}},
        {EVHTTP_REQ_POST, "/mining/1/stop", JobJson("stopped", false, 42, false, "null", 0)},
    }};
    CBlockHeader header = Header();
    uint64_t max_tries{100};
    ArgsManager args;
    ConfigureArgs(args, server);
    node::CtamMiningBackend backend{args};

    bool solved{true};
    std::exception_ptr failure;
    std::thread miner{[&] {
        try {
            solved = backend.SolveHeader(m_interrupt, header, max_tries, /*expected_trunk_height=*/0, uint256::ONE);
        } catch (...) {
            failure = std::current_exception();
        }
    }};

    bool job_polled{false};
    for (int attempt = 0; attempt < 1000; ++attempt) {
        if (HasRequestPath(server.Requests(), "/mining/1")) {
            job_polled = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    node::NotifyCtamTipChanged();
    miner.join();

    BOOST_REQUIRE(job_polled);
    if (failure) std::rethrow_exception(failure);
    BOOST_CHECK(!solved);
    BOOST_CHECK_EQUAL(header.nNonce, 0U);
    BOOST_CHECK(HasRequestPath(server.Requests(), "/mining/1/stop"));
    BOOST_CHECK(!HasBranchCommitRequest(server.Requests()));
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(malformed_winning_job_is_rejected)
{
    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status", StatusJson()},
        {EVHTTP_REQ_POST, "/mining", JobJson("running", false, 42, false, "null", 0)},
        {EVHTTP_REQ_GET, "/mining/1", JobJson("completed", true, 42, false, "7", 8)},
    }};

    CBlockHeader header = Header();
    uint64_t max_tries{100};
    ArgsManager args;
    ConfigureArgs(args, server);
    BOOST_CHECK_THROW(node::CtamMiningBackend{args}.SolveHeader(m_interrupt, header, max_tries, /*expected_trunk_height=*/0, uint256::ONE), std::runtime_error);
    BOOST_CHECK_EQUAL(header.nNonce, 0U);
    BOOST_CHECK(!HasBranchCommitRequest(server.Requests()));
}

BOOST_AUTO_TEST_CASE(winning_job_rechecks_ctam_trunk_before_replay_and_commit)
{
    for (const auto& stale_status : {
             StatusJson(/*bng_height=*/0, /*bng_block_hash=*/uint256::ZERO.ToString()),
             StatusJson(/*bng_height=*/0, /*bng_block_hash=*/uint256::ONE.ToString(), /*context_size=*/CTAM_CONTEXT_SIZE + 1),
         }) {
        MockCtamServer server{{
            {EVHTTP_REQ_GET, "/status", StatusJson()},
            {EVHTTP_REQ_POST, "/mining", JobJson("running", false, 42, false, "null", 0)},
            {EVHTTP_REQ_GET, "/mining/1", JobJson("completed", true, 42, true, "7", 8)},
            {EVHTTP_REQ_GET, "/status", stale_status},
        }};

        CBlockHeader header = Header();
        uint64_t max_tries{100};
        ArgsManager args;
        ConfigureArgs(args, server);
        BOOST_CHECK_THROW(node::CtamMiningBackend{args}.SolveHeader(m_interrupt, header, max_tries, /*expected_trunk_height=*/0, uint256::ONE), std::runtime_error);
        BOOST_CHECK_EQUAL(header.nNonce, 0U);

        const auto requests = server.Requests();
        BOOST_REQUIRE_EQUAL(requests.size(), 4U);
        BOOST_CHECK_EQUAL(requests[0].path, "/status");
        BOOST_CHECK_EQUAL(requests[1].path, "/mining");
        BOOST_CHECK_EQUAL(requests[2].path, "/mining/1");
        BOOST_CHECK_EQUAL(requests[3].path, "/status");
        BOOST_CHECK(!HasRequestPath(requests, "/crypto/cta_sha256"));
        BOOST_CHECK(!HasBranchCommitRequest(requests));
        BOOST_CHECK(!server.SawUnexpectedRequest());
    }
}

BOOST_AUTO_TEST_CASE(verify_header_uses_disposable_parent_branch_and_retains_lineage)
{
    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status", StatusJson()},
        {EVHTTP_REQ_POST, "/branches", R"({"new_branch_key":1})"},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256", R"({"digest_hex":"0102030405060708090001020304050607080900010203040506070809000102","branch_key":9,"branch_kept":true,"injection_rounds_difficulty":16,"rounds":64})"},
        {EVHTTP_REQ_DELETE, "/branches/1", R"({"status":"deleted","branch_key":1})"},
    }};

    const CBlockHeader header = Header();
    ArgsManager args;
    ConfigureArgs(args, server);
    BOOST_CHECK(VerifyHeaderForTest(node::CtamMiningBackend{args}, header, /*expected_trunk_height=*/0, uint256::ONE));

    const auto requests = server.Requests();
    BOOST_REQUIRE_EQUAL(requests.size(), 4U);
    BOOST_CHECK_EQUAL(requests[1].path, "/branches");
    BOOST_CHECK_EQUAL(requests[2].path, "/crypto/cta_sha256");
    BOOST_CHECK_EQUAL(requests[3].path, "/branches/1");
    const UniValue branch_request = ParseBody(requests[1].body);
    BOOST_CHECK_EQUAL(branch_request["expect_height"].getInt<int>(), 0);
    BOOST_CHECK_EQUAL(branch_request["expect_block_hash"].get_str(), uint256::ONE.ToString());
    const UniValue verify_request = ParseBody(requests[2].body);
    BOOST_CHECK(verify_request.exists("payload_hex"));
    BOOST_CHECK(!verify_request.exists("nonce_start"));
    BOOST_CHECK(!verify_request.exists("nonce_end"));
    BOOST_CHECK_EQUAL(verify_request["clone_from"].getInt<int>(), 1);
    BOOST_CHECK_EQUAL(verify_request["expect_height"].getInt<int>(), 0);
    BOOST_CHECK_EQUAL(verify_request["expect_block_hash"].get_str(), uint256::ONE.ToString());
    BOOST_REQUIRE(verify_request["keep_branch"].isBool());
    BOOST_CHECK(verify_request["keep_branch"].get_bool());
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(verify_header_rewinds_to_off_tip_parent_without_mutating_trunk)
{
    const uint256 trunk_hash{uint256::ZERO};
    const uint256 parent_hash{uint256::ONE};
    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status",
         StatusJsonWithRewind(/*bng_height=*/3, trunk_hash, /*context_size=*/28,
                              /*rewind_usable_depth=*/2, /*rewind_oldest_height=*/1,
                              parent_hash, /*rewind_oldest_context_size=*/CTAM_CONTEXT_SIZE)},
        {EVHTTP_REQ_POST, "/branches", R"({"new_branch_key":1})"},
        {EVHTTP_REQ_POST, "/branches/1/rewind",
         strprintf(R"({"status":"rewound","branch_key":1,"tip_height":3,"tip_block_hash":"%s","back_to_height":1,"back_to_block_hash":"%s","num_of_commits":2,"overlay_entries":42,"ctx_seed":7,"context_size":27,"rewind_depth":2})",
                   trunk_hash.ToString(), parent_hash.ToString())},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256", R"({"digest_hex":"0102030405060708090001020304050607080900010203040506070809000102","branch_key":9,"branch_kept":true,"injection_rounds_difficulty":16,"rounds":64})"},
        {EVHTTP_REQ_DELETE, "/branches/1", R"({"status":"deleted","branch_key":1})"},
    }};

    ArgsManager args;
    ConfigureArgs(args, server);
    const auto result{VerifyHeaderForTest(node::CtamMiningBackend{args}, 
        Header(), /*expected_parent_height=*/1, parent_hash,
        /*expected_parent_context_size=*/CTAM_CONTEXT_SIZE)};
    BOOST_CHECK(result);

    const auto requests{server.Requests()};
    BOOST_REQUIRE_EQUAL(requests.size(), 5U);
    const UniValue fork_request{ParseBody(requests[1].body)};
    BOOST_CHECK_EQUAL(fork_request["expect_height"].getInt<uint64_t>(), 3U);
    BOOST_CHECK_EQUAL(fork_request["expect_block_hash"].get_str(), trunk_hash.ToString());

    const UniValue rewind_request{ParseBody(requests[2].body)};
    BOOST_CHECK_EQUAL(rewind_request["tip_height"].getInt<uint64_t>(), 3U);
    BOOST_CHECK_EQUAL(rewind_request["tip_block_hash"].get_str(), trunk_hash.ToString());
    BOOST_CHECK_EQUAL(rewind_request["tip_context_size"].getInt<uint32_t>(), 28U);
    BOOST_CHECK_EQUAL(rewind_request["back_to_height"].getInt<uint64_t>(), 1U);
    BOOST_CHECK_EQUAL(rewind_request["back_to_block_hash"].get_str(), parent_hash.ToString());
    BOOST_CHECK_EQUAL(rewind_request["back_to_context_size"].getInt<uint32_t>(), CTAM_CONTEXT_SIZE);
    BOOST_CHECK_EQUAL(rewind_request["num_of_commits"].getInt<uint64_t>(), 2U);

    const UniValue verify_request{ParseBody(requests[3].body)};
    BOOST_CHECK_EQUAL(verify_request["clone_from"].getInt<uint64_t>(), 1U);
    BOOST_CHECK_EQUAL(verify_request["context_size_difficulty"].getInt<uint32_t>(), CTAM_CONTEXT_SIZE);
    BOOST_CHECK_EQUAL(verify_request["expect_height"].getInt<uint64_t>(), 3U);
    BOOST_CHECK_EQUAL(verify_request["expect_block_hash"].get_str(), trunk_hash.ToString());
    BOOST_CHECK(!HasVerificationForbiddenMutation(requests));
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(verify_header_rewinds_to_common_ancestor_and_replays_competing_parent)
{
    const auto hash = [](int value) {
        return uint256::FromHex(strprintf("%064x", value)).value();
    };
    const uint256 genesis_hash{hash(10)};
    const uint256 common_hash{hash(11)};
    const uint256 trunk_child_hash{hash(12)};
    const uint256 trunk_tip_hash{hash(13)};
    const uint256 side_parent_hash{hash(14)};

    CBlockIndex genesis{Header()};
    CBlockIndex common{Header()};
    CBlockIndex trunk_child{Header()};
    CBlockIndex trunk_tip{Header()};
    CBlockIndex side_parent{Header()};
    genesis.phashBlock = &genesis_hash;
    common.phashBlock = &common_hash;
    trunk_child.phashBlock = &trunk_child_hash;
    trunk_tip.phashBlock = &trunk_tip_hash;
    side_parent.phashBlock = &side_parent_hash;
    common.pprev = &genesis;
    trunk_child.pprev = &common;
    trunk_tip.pprev = &trunk_child;
    side_parent.pprev = &common;
    genesis.nHeight = 0;
    common.nHeight = 1;
    trunk_child.nHeight = 2;
    trunk_tip.nHeight = 3;
    side_parent.nHeight = 2;

    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status",
         StatusJsonWithRewind(/*bng_height=*/3, trunk_tip_hash,
                              /*context_size=*/CTAM_CONTEXT_SIZE,
                              /*rewind_usable_depth=*/2,
                              /*rewind_oldest_height=*/1, common_hash,
                              /*rewind_oldest_context_size=*/CTAM_CONTEXT_SIZE)},
        {EVHTTP_REQ_POST, "/branches", R"({"new_branch_key":1})"},
        {EVHTTP_REQ_POST, "/branches/1/rewind",
         strprintf(R"({"status":"rewound","branch_key":1,"tip_height":3,"tip_block_hash":"%s","back_to_height":1,"back_to_block_hash":"%s","num_of_commits":2,"overlay_entries":42,"ctx_seed":7,"context_size":27,"rewind_depth":2})",
                   trunk_tip_hash.ToString(), common_hash.ToString())},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256", R"({"digest_hex":"0102030405060708090001020304050607080900010203040506070809000102","branch_key":2,"branch_kept":true,"injection_rounds_difficulty":16,"rounds":64})"},
        {EVHTTP_REQ_DELETE, "/branches/1", R"({"status":"deleted","branch_key":1})"},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256", R"({"digest_hex":"0102030405060708090001020304050607080900010203040506070809000102","branch_key":3,"branch_kept":true,"injection_rounds_difficulty":16,"rounds":64})"},
        {EVHTTP_REQ_DELETE, "/branches/2", R"({"status":"deleted","branch_key":2})"},
    }};

    ArgsManager args;
    ConfigureArgs(args, server);
    const auto result{VerifyHeaderForTest(node::CtamMiningBackend{args}, 
        Header(), /*expected_parent_height=*/2, side_parent_hash,
        /*expected_parent_context_size=*/CTAM_CONTEXT_SIZE,
        &side_parent, &trunk_tip)};
    BOOST_CHECK(result);

    const auto requests{server.Requests()};
    BOOST_REQUIRE_EQUAL(requests.size(), 7U);
    const UniValue rewind_request{ParseBody(requests[2].body)};
    BOOST_CHECK_EQUAL(rewind_request["back_to_height"].getInt<uint64_t>(), 1U);
    BOOST_CHECK_EQUAL(rewind_request["back_to_block_hash"].get_str(), common_hash.ToString());
    const UniValue parent_replay{ParseBody(requests[3].body)};
    BOOST_CHECK_EQUAL(parent_replay["clone_from"].getInt<uint64_t>(), 1U);
    const UniValue candidate_verify{ParseBody(requests[5].body)};
    BOOST_CHECK_EQUAL(candidate_verify["clone_from"].getInt<uint64_t>(), 2U);
    BOOST_CHECK(!HasVerificationForbiddenMutation(requests));
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(verify_header_rejects_wrong_rewind_response_metadata)
{
    const uint256 trunk_hash{uint256::ZERO};
    const uint256 parent_hash{uint256::ONE};
    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status",
         StatusJsonWithRewind(/*bng_height=*/3, trunk_hash, /*context_size=*/28,
                              /*rewind_usable_depth=*/2, /*rewind_oldest_height=*/1,
                              parent_hash, /*rewind_oldest_context_size=*/CTAM_CONTEXT_SIZE)},
        {EVHTTP_REQ_POST, "/branches", R"({"new_branch_key":1})"},
        {EVHTTP_REQ_POST, "/branches/1/rewind",
         strprintf(R"({"status":"rewound","branch_key":1,"tip_height":3,"tip_block_hash":"%s","back_to_height":2,"back_to_block_hash":"%s","num_of_commits":1,"overlay_entries":42,"ctx_seed":7,"context_size":27,"rewind_depth":2})",
                   trunk_hash.ToString(), uint256::ZERO.ToString())},
        {EVHTTP_REQ_DELETE, "/branches/1", R"({"status":"deleted","branch_key":1})"},
    }};

    ArgsManager args;
    ConfigureArgs(args, server);
    const auto result{VerifyHeaderForTest(node::CtamMiningBackend{args}, 
        Header(), /*expected_parent_height=*/1, parent_hash,
        /*expected_parent_context_size=*/CTAM_CONTEXT_SIZE)};
    BOOST_CHECK(result.status == node::CtamVerificationStatus::BRANCH_STATE_MISMATCH);
    BOOST_CHECK(!HasRequestPath(server.Requests(), "/crypto/cta_sha256"));
    BOOST_CHECK(!HasVerificationForbiddenMutation(server.Requests()));
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(verify_ordered_headers_chain_one_retained_lineage)
{
    CBlockHeader first{Header()};
    CBlockHeader second{Header()};
    second.nNonce = 1;

    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status", StatusJson()},
        {EVHTTP_REQ_POST, "/branches", R"({"new_branch_key":1})"},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256", R"({"digest_hex":"0102030405060708090001020304050607080900010203040506070809000102","branch_key":9,"branch_kept":true,"injection_rounds_difficulty":16,"rounds":64})"},
        {EVHTTP_REQ_DELETE, "/branches/1", R"({"status":"deleted","branch_key":1})"},
        {EVHTTP_REQ_GET, "/status", StatusJson()},
        {EVHTTP_REQ_GET, "/branches/9", R"({"key":9,"name":null,"parent_trunk_hash":"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855","context_size":27,"orphan":false,"cxor_count":16,"overlay_entries":42,"last_ctx_seed":7,"rewind":null})"},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256", R"({"digest_hex":"0102030405060708090001020304050607080900010203040506070809000102","branch_key":10,"branch_kept":true,"injection_rounds_difficulty":16,"rounds":64})"},
    }};

    ArgsManager args;
    ConfigureArgs(args, server);
    node::CtamMiningBackend backend{args};
    const auto first_result{VerifyHeaderForTest(backend, first, /*expected_parent_height=*/0, uint256::ONE)};
    BOOST_REQUIRE(first_result);
    second.hashPrevBlock = first_result.pow_hash;
    BOOST_CHECK(VerifyHeaderForTest(backend, second, /*expected_parent_height=*/1, first_result.pow_hash,
                                    /*expected_parent_context_size=*/CTAM_CONTEXT_SIZE));

    const auto requests{server.Requests()};
    BOOST_REQUIRE_EQUAL(requests.size(), 7U);
    BOOST_CHECK_EQUAL(CountRequestPath(requests, "/branches"), 1U);
    BOOST_CHECK(!HasRequestPath(requests, "/branches/9/rewind"));
    const UniValue second_verify_request{ParseBody(requests[6].body)};
    BOOST_CHECK_EQUAL(second_verify_request["clone_from"].getInt<uint64_t>(), 9U);
    BOOST_REQUIRE(second_verify_request["keep_branch"].isBool());
    BOOST_CHECK(second_verify_request["keep_branch"].get_bool());
    BOOST_CHECK_EQUAL(second_verify_request["expect_height"].getInt<uint64_t>(), 0U);
    BOOST_CHECK_EQUAL(second_verify_request["expect_block_hash"].get_str(), uint256::ONE.ToString());
    BOOST_CHECK(!HasVerificationForbiddenMutation(requests));
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(verify_first_header_maps_genesis_to_ctam_zero_state)
{
    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status", StatusJsonWithoutBngMetadata()},
        {EVHTTP_REQ_POST, "/branches", R"({"new_branch_key":2})"},
        // The fork's own report of which trunk generation it landed on. S0 has
        // no (height, hash) pair to pass as a tip precondition, so this is how
        // the path fails closed on a trunk that moved under it.
        {EVHTTP_REQ_GET, "/branches/2", R"({"key":2,"name":null,"parent_trunk_hash":")" "c5a1b4c390b9a2a4ea261c1f77e236fea035c7cb5ac5cd57323891fb84dc0ad9" R"(","context_size":27,"orphan":false,"cxor_count":0,"overlay_entries":0,"last_ctx_seed":null,"rewind":null})"},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256", R"({"digest_hex":"0102030405060708090001020304050607080900010203040506070809000102","branch_key":10,"branch_kept":true,"injection_rounds_difficulty":16,"rounds":64})"},
        {EVHTTP_REQ_DELETE, "/branches/2", R"({"status":"deleted","branch_key":2})"},
    }};

    const CBlockHeader header = Header();
    ArgsManager args;
    ConfigureArgs(args, server);
    BOOST_CHECK(VerifyHeaderForTest(node::CtamMiningBackend{args}, 
        header, /*expected_parent_height=*/0, uint256::ONE, CTAM_CONTEXT_SIZE));

    const auto requests = server.Requests();
    BOOST_REQUIRE_EQUAL(requests.size(), 5U);
    const UniValue branch_request = ParseBody(requests[1].body);
    BOOST_CHECK(!branch_request.exists("expect_height"));
    BOOST_CHECK(!branch_request.exists("expect_block_hash"));
    BOOST_CHECK_EQUAL(requests[2].path, "/branches/2");
    const UniValue verify_request = ParseBody(requests[3].body);
    BOOST_CHECK_EQUAL(verify_request["clone_from"].getInt<int>(), 2);
    BOOST_CHECK(!verify_request.exists("expect_height"));
    BOOST_CHECK(!verify_request.exists("expect_block_hash"));
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

//! The repair for the one verification path that used to fail open.
//!
//! A trunk that moved between the /status read and the fork gives the branch a
//! different parent_trunk_hash. Before CTAM-0008 there was nothing to compare,
//! because S0 had no identity and no (height, hash) pair to pass as a
//! precondition, so the header was verified against whatever the trunk had
//! become. See spec/08-genesis-and-height-zero.md §6.1 defect 2.
BOOST_AUTO_TEST_CASE(verify_genesis_parent_fails_closed_when_the_trunk_moved)
{
    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status", StatusJsonWithoutBngMetadata()},
        {EVHTTP_REQ_POST, "/branches", R"({"new_branch_key":2})"},
        // Forked off a trunk that is no longer S0: something committed between
        // the status read and the fork.
        {EVHTTP_REQ_GET, "/branches/2", R"({"key":2,"name":null,"parent_trunk_hash":"00000000c0ffee0000000000000000000000000000000000000000000000002a","context_size":27,"orphan":false,"cxor_count":0,"overlay_entries":0,"last_ctx_seed":null,"rewind":null})"},
        {EVHTTP_REQ_DELETE, "/branches/2", R"({"status":"deleted","branch_key":2})"},
    }};

    const CBlockHeader header = Header();
    ArgsManager args;
    ConfigureArgs(args, server);
    const auto result{VerifyHeaderForTest(node::CtamMiningBackend{args},
        header, /*expected_parent_height=*/0, uint256::ONE)};

    // Cannot-tell, not invalid: the trunk moved, the header was never hashed,
    // and nothing was learned about the header itself.
    BOOST_CHECK(result.status == node::CtamVerificationStatus::BRANCH_STATE_MISMATCH);
    BOOST_CHECK(result.status != node::CtamVerificationStatus::INVALID_HEADER);

    const auto requests = server.Requests();
    BOOST_CHECK(!HasRequestPath(requests, "/crypto/cta_sha256"));
    BOOST_CHECK(!HasBranchCommitRequest(requests));
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(verify_header_rebuilds_once_after_tip_mismatch)
{
    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status", StatusJson()},
        {EVHTTP_REQ_POST, "/branches", R"({"new_branch_key":1})"},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256",
         R"({"type":"about:blank","title":"Conflict","status":409,"code":"tip-mismatch","detail":"trunk generation changed"})", 409},
        {EVHTTP_REQ_DELETE, "/branches/1", R"({"status":"deleted","branch_key":1})"},
        {EVHTTP_REQ_GET, "/status", StatusJson()},
        {EVHTTP_REQ_POST, "/branches", R"({"new_branch_key":2})"},
        {EVHTTP_REQ_POST, "/crypto/cta_sha256", R"({"digest_hex":"0102030405060708090001020304050607080900010203040506070809000102","branch_key":10,"branch_kept":true,"injection_rounds_difficulty":16,"rounds":64})"},
        {EVHTTP_REQ_DELETE, "/branches/2", R"({"status":"deleted","branch_key":2})"},
    }};

    const CBlockHeader header = Header();
    ArgsManager args;
    ConfigureArgs(args, server);
    const auto result{VerifyHeaderForTest(node::CtamMiningBackend{args}, 
        header, /*expected_parent_height=*/0, uint256::ONE)};
    BOOST_CHECK(result);
    BOOST_CHECK(result.status == node::CtamVerificationStatus::VALID);

    const auto requests{server.Requests()};
    BOOST_REQUIRE_EQUAL(requests.size(), 8U);
    BOOST_CHECK_EQUAL(CountRequestPath(requests, "/status"), 2U);
    BOOST_CHECK_EQUAL(CountRequestPath(requests, "/branches"), 2U);
    BOOST_CHECK_EQUAL(CountRequestPath(requests, "/crypto/cta_sha256"), 2U);
    for (const size_t request_index : {size_t{2}, size_t{6}}) {
        const UniValue body{ParseBody(requests[request_index].body)};
        BOOST_CHECK_EQUAL(body["expect_height"].getInt<int>(), 0);
        BOOST_CHECK_EQUAL(body["expect_block_hash"].get_str(), uint256::ONE.ToString());
    }
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(verify_header_failure_taxonomy)
{
    {
        MockCtamServer server{{
            {EVHTTP_REQ_GET, "/status", StatusJson()},
            {EVHTTP_REQ_POST, "/branches", R"({"new_branch_key":1})"},
            {EVHTTP_REQ_POST, "/crypto/cta_sha256", R"({"digest_hex":"ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff","branch_key":9,"branch_kept":true,"injection_rounds_difficulty":16,"rounds":64})"},
            {EVHTTP_REQ_DELETE, "/branches/1", R"({"status":"deleted","branch_key":1})"},
            {EVHTTP_REQ_DELETE, "/branches/9", R"({"status":"deleted","branch_key":9})"},
        }};
        ArgsManager args;
        ConfigureArgs(args, server);
        const auto result{VerifyHeaderForTest(node::CtamMiningBackend{args}, 
            Header(), /*expected_parent_height=*/0, uint256::ONE)};
        BOOST_CHECK(result.status == node::CtamVerificationStatus::INVALID_HEADER);
        BOOST_CHECK(result.problem_code.empty());
        BOOST_CHECK(!server.SawUnexpectedRequest());
    }

    {
        MockCtamServer server{{
            {EVHTTP_REQ_GET, "/status", StatusJson()},
            {EVHTTP_REQ_POST, "/branches", R"({"new_branch_key":1})"},
            {EVHTTP_REQ_POST, "/crypto/cta_sha256",
             R"({"type":"about:blank","title":"Unprocessable Entity","status":422,"code":"context-size-mismatch","detail":"selected branch has another size"})", 422},
            {EVHTTP_REQ_DELETE, "/branches/1", R"({"status":"deleted","branch_key":1})"},
        }};
        ArgsManager args;
        ConfigureArgs(args, server);
        const auto result{VerifyHeaderForTest(node::CtamMiningBackend{args}, 
            Header(), /*expected_parent_height=*/0, uint256::ONE)};
        BOOST_CHECK(result.status == node::CtamVerificationStatus::BRANCH_STATE_MISMATCH);
        BOOST_CHECK_EQUAL(result.problem_code, "context-size-mismatch");
        BOOST_CHECK(!server.SawUnexpectedRequest());
    }

    std::string unavailable_url;
    {
        MockCtamServer server{{}};
        unavailable_url = server.Url();
    }
    ArgsManager unavailable_args;
    unavailable_args.ForceSetArg("-ctamresturl", unavailable_url);
    unavailable_args.ForceSetArg("-ctamtimeoutms", "1");
    const auto unavailable{VerifyHeaderForTest(node::CtamMiningBackend{unavailable_args}, 
        Header(), /*expected_parent_height=*/0, uint256::ONE)};
    BOOST_CHECK(unavailable.status == node::CtamVerificationStatus::BACKEND_UNAVAILABLE);

    {
        MockCtamServer server{{
            {EVHTTP_REQ_GET, "/status", StatusJson()},
            {EVHTTP_REQ_POST, "/branches", R"({"new_branch_key":1})"},
            {EVHTTP_REQ_POST, "/crypto/cta_sha256",
             R"({"type":"about:blank","title":"Conflict","status":409,"code":"tip-mismatch","detail":"trunk generation changed"})", 409},
            {EVHTTP_REQ_DELETE, "/branches/1", R"({"status":"deleted","branch_key":1})"},
            {EVHTTP_REQ_GET, "/status", StatusJson()},
            {EVHTTP_REQ_POST, "/branches", R"({"new_branch_key":2})"},
            {EVHTTP_REQ_POST, "/crypto/cta_sha256",
             R"({"type":"about:blank","title":"Conflict","status":409,"code":"tip-mismatch","detail":"trunk generation changed again"})", 409},
            {EVHTTP_REQ_DELETE, "/branches/2", R"({"status":"deleted","branch_key":2})"},
        }};
        ArgsManager args;
        ConfigureArgs(args, server);
        const auto result{VerifyHeaderForTest(node::CtamMiningBackend{args}, 
            Header(), /*expected_parent_height=*/0, uint256::ONE)};
        BOOST_CHECK(result.status == node::CtamVerificationStatus::TRUNK_MOVED);
        BOOST_CHECK_EQUAL(result.problem_code, "tip-mismatch");
        BOOST_CHECK_EQUAL(CountRequestPath(server.Requests(), "/status"), 2U);
        BOOST_CHECK(!server.SawUnexpectedRequest());
    }
}

BOOST_AUTO_TEST_CASE(verify_header_timeout_obeys_millisecond_bound_and_is_not_invalid_pow)
{
    MockCtamServer server{{
        {EVHTTP_REQ_GET, "/status", StatusJson(), HTTP_OK, std::chrono::milliseconds{250}},
    }};
    ArgsManager args;
    ConfigureArgs(args, server);
    args.ForceSetArg("-ctamtimeoutms", "25");

    const auto start{std::chrono::steady_clock::now()};
    const auto result{VerifyHeaderForTest(node::CtamMiningBackend{args},
        Header(), /*expected_parent_height=*/0, uint256::ONE)};
    const auto elapsed{std::chrono::steady_clock::now() - start};

    BOOST_CHECK(result.status == node::CtamVerificationStatus::BACKEND_UNAVAILABLE);
    BOOST_CHECK(result.status != node::CtamVerificationStatus::INVALID_HEADER);
    BOOST_CHECK(result.detail.find("timeout reached") != std::string::npos);
    // A seconds-only libevent timeout would take at least one second here.
    BOOST_CHECK(elapsed < std::chrono::milliseconds{500});
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(verify_header_rejects_stale_ctam_trunk_without_hashing)
{
    for (const auto& stale_status : {
             StatusJsonWithoutHeight(),
             StatusJsonWithoutBlockHash(),
         }) {
        MockCtamServer server{{
            {EVHTTP_REQ_GET, "/status", stale_status},
        }};

        const CBlockHeader header = Header();
        ArgsManager args;
        ConfigureArgs(args, server);
        const auto result{VerifyHeaderForTest(node::CtamMiningBackend{args}, 
            header, /*expected_trunk_height=*/0, uint256::ONE)};
        BOOST_CHECK(result.status == node::CtamVerificationStatus::BRANCH_STATE_MISMATCH);

        const auto requests = server.Requests();
        BOOST_REQUIRE_EQUAL(requests.size(), 1U);
        BOOST_CHECK_EQUAL(requests[0].path, "/status");
        BOOST_CHECK(!HasRequestPath(requests, "/crypto/cta_sha256"));
        BOOST_CHECK(!HasBranchCommitRequest(requests));
        BOOST_CHECK(!server.SawUnexpectedRequest());
    }
}

BOOST_AUTO_TEST_SUITE_END()
