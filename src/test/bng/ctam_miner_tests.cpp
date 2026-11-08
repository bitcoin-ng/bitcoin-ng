// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chain.h>
#include <chainparams.h>
#include <common/args.h>
#include <compat/compat.h>
#include <crypto/ctam_client.h>
#include <crypto/ctam_mining.h>
#include <node/context.h>
#include <crypto/ctam_trunk_identity.h>
#include <node/ctam_miner.h>
#include <node/ctam_sync.h>
#include <pow.h>
#include <primitives/block.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <univalue.h>
#include <util/strencodings.h>
#include <util/signalinterrupt.h>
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
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr uint32_t EASY_ENERGY_DIFFICULTY{0x207fffff};
constexpr uint32_t CTAM_CONTEXT_SIZE{27};
constexpr uint8_t CTAM_MINOR_ROUNDS{BNG_MINOR_WORK_ROUNDS_FIXED};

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

//! This network's genesis block id, for fixtures that need a real one.
//!
//! Read from chainparams rather than written as a literal: a block id is a
//! CTA-SHA256 digest, so it changes whenever the network's genesis is re-mined,
//! and a pasted constant would go stale silently. Fixtures that only need *some*
//! 32-byte value should not use this -- they should use an obviously synthetic
//! one, so a reader can tell which fixtures are claiming to be genesis.
uint256 GenesisId()
{
    return Params().GetConsensus().hashGenesisBlock;
}

//! A block hash or digest as the API writes it, uint256::ToString(), for a
//! value small enough to meet EASY_ENERGY_DIFFICULTY.
std::string LowHash(uint8_t tag)
{
    return strprintf("%062x%02x", 0, tag);
}

//! A digest that misses every usable target.
std::string HighHash()
{
    return std::string(64, 'f');
}

std::string ConnectedJson(const std::string& hash, uint32_t height)
{
    return strprintf(R"({"hash":"%s","nHeight":%u,"composite_index":{"e":0,"k":0,"l":%u},"digest":"%s"})",
                     hash, height, height, hash);
}

std::string RefusalJson(const std::string& code, const std::string& extra = {})
{
    return strprintf(R"({"error":"refused","code":"%s"%s})", code, extra);
}

CBlockHeader Header()
{
    CBlockHeader header;
    header.nVersion = 4;
    header.hashPrevBlock = GenesisId();
    header.hashMerkleRoot = GenesisId();
    header.nTime = 1'700'000'000;
    header.nBits = EASY_ENERGY_DIFFICULTY;
    header.nMajorWorkCtxSize = CTAM_CONTEXT_SIZE;
    header.nMinorWorkRounds = CTAM_MINOR_ROUNDS;
    header.nHeight = 1;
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
    return value;
}

WorkRequirements Expected(const CBlockHeader& header)
{
    return {.nBits = header.nBits, .nMajorWorkCtxSize = header.nMajorWorkCtxSize, .nMinorWorkRounds = header.nMinorWorkRounds};
}

//! These tests use regtest-difficulty headers (EASY_ENERGY_DIFFICULTY). The
//! suite fixture is mainnet, whose powLimit such a target exceeds, so name the
//! chain the headers actually belong to.
const Consensus::Params& RegtestConsensus()
{
    static const auto params{CreateChainParams(ArgsManager{}, ChainType::REGTEST)};
    return params->GetConsensus();
}

//! A three-block index, genesis <- a <- b, standing in for a node's block tree.
struct IndexChain {
    uint256 hashes[3]{GenesisId(), uint256{ParseHex(LowHash(0xa1))}, uint256{ParseHex(LowHash(0xb2))}};
    CBlockIndex blocks[3];

    IndexChain()
    {
        for (int i{0}; i < 3; ++i) {
            blocks[i].nHeight = i;
            blocks[i].nVersion = 4;
            blocks[i].nTime = 1'700'000'000 + i;
            blocks[i].nBits = EASY_ENERGY_DIFFICULTY;
            blocks[i].nMajorWorkCtxSize = CTAM_CONTEXT_SIZE;
            blocks[i].nMinorWorkRounds = CTAM_MINOR_ROUNDS;
            blocks[i].phashBlock = &hashes[i];
            blocks[i].pprev = i == 0 ? nullptr : &blocks[i - 1];
        }
    }

    std::string Hash(int i) const { return hashes[i].ToString(); }
};

node::CtamPowHashResult Verify(const MockCtamServer& server, const CBlockHeader& header, const CBlockIndex* parent = nullptr)
{
    ArgsManager args;
    ConfigureArgs(args, server);
    return node::CtamMiningBackend{args}.GetPowHash(header, Expected(header), parent, RegtestConsensus());
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(ctam_miner_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(options_and_serialized_header)
{
    ArgsManager args;
    args.ForceSetArg("-ctamresturl", "http://127.0.0.1:18080/base/");
    args.ForceSetArg("-ctamtimeoutms", "1234");

    const auto options = node::GetCtamMiningOptions(args);
    BOOST_CHECK_EQUAL(options.client_options.base_url, "http://127.0.0.1:18080/base/");
    BOOST_CHECK_EQUAL(options.client_options.timeout_ms, 1234);

    CBlockHeader header{Header()};
    header.nNonce = 0x11223344;
    const auto bytes{SerializeCtamHeader(header)};
    BOOST_REQUIRE_EQUAL(bytes.size(), BNG_HEADER_V2_SIZE);
    // The nonce is the first four bytes, little-endian (ctam CTAM-0010).
    BOOST_CHECK_EQUAL(bytes[0], 0x44);
    BOOST_CHECK_EQUAL(bytes[3], 0x11);
}

//! A proof-of-work digest is a little-endian 256-bit integer, exactly as Bitcoin
//! Core reads a block hash. The two vectors below are chosen so the two readings
//! disagree, so a big-endian comparison flips both assertions instead of passing
//! quietly. The CTAM server pins the same rule in its rest_mining.rs /
//! rest_crypto_mine_csha256.rs tests; the two sides must never diverge.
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

//! CTAM-0009's outcome table, one case per row: what each answer to
//! POST /blocks/connect means to validation.
BOOST_AUTO_TEST_CASE(verify_maps_every_connect_answer)
{
    const CBlockHeader header{Header()};
    struct Row {
        std::string name;
        MockReply reply;
        node::CtamVerificationStatus status;
        std::string pow_hash;
    };
    const std::vector<Row> rows{
        {"connected", {EVHTTP_REQ_POST, "/blocks/connect", ConnectedJson(LowHash(1), 1), 201},
         node::CtamVerificationStatus::VALID, LowHash(1)},
        {"already connected", {EVHTTP_REQ_POST, "/blocks/connect", RefusalJson("already-connected", strprintf(R"(,"hash":"%s")", LowHash(2))), 409},
         node::CtamVerificationStatus::VALID, LowHash(2)},
        {"connected, misses the expected target", {EVHTTP_REQ_POST, "/blocks/connect", ConnectedJson(HighHash(), 1), 201},
         node::CtamVerificationStatus::INVALID_HEADER, HighHash()},
        {"bad-pow", {EVHTTP_REQ_POST, "/blocks/connect", RefusalJson("bad-pow"), 409},
         node::CtamVerificationStatus::INVALID_HEADER, ""},
        {"bad-height", {EVHTTP_REQ_POST, "/blocks/connect", RefusalJson("bad-height"), 409},
         node::CtamVerificationStatus::BRANCH_STATE_MISMATCH, ""},
        {"bad-width", {EVHTTP_REQ_POST, "/blocks/connect", RefusalJson("bad-width"), 409},
         node::CtamVerificationStatus::BRANCH_STATE_MISMATCH, ""},
        {"parent not connected, no index to repair from", {EVHTTP_REQ_POST, "/blocks/connect", RefusalJson("parent-not-connected"), 404},
         node::CtamVerificationStatus::BRANCH_STATE_MISMATCH, ""},
        {"server error", {EVHTTP_REQ_POST, "/blocks/connect", R"({"error":"boom"})", HTTP_INTERNAL},
         node::CtamVerificationStatus::BACKEND_UNAVAILABLE, ""},
    };
    for (const Row& row : rows) {
        BOOST_TEST_CONTEXT(row.name)
        {
            MockCtamServer server{{row.reply}};
            const auto result{Verify(server, header)};
            BOOST_CHECK(result.status == row.status);
            if (!row.pow_hash.empty()) BOOST_CHECK_EQUAL(result.pow_hash.ToString(), row.pow_hash);
            const auto requests{server.Requests()};
            BOOST_REQUIRE_EQUAL(requests.size(), 1U);
            BOOST_CHECK_EQUAL(ParseBody(requests[0].body)["header_hex"].get_str(), HexStr(SerializeCtamHeader(header)));
            BOOST_CHECK(!server.SawUnexpectedRequest());
        }
    }
}

BOOST_AUTO_TEST_CASE(verify_connects_the_missing_lineage_first)
{
    IndexChain chain;
    CBlockHeader header{Header()};
    header.hashPrevBlock = chain.hashes[2];
    header.nHeight = 3;

    // The server lacks b and a, has genesis: a and b are connected, oldest
    // first, and then the header again.
    MockCtamServer server{{
        {EVHTTP_REQ_POST, "/blocks/connect", RefusalJson("parent-not-connected"), 404},
        {EVHTTP_REQ_GET, "/blocks/" + chain.Hash(2) + "/context", RefusalJson("not-found"), 404},
        {EVHTTP_REQ_GET, "/blocks/" + chain.Hash(1) + "/context", RefusalJson("not-found"), 404},
        {EVHTTP_REQ_POST, "/blocks/connect", ConnectedJson(chain.Hash(1), 1), 201},
        {EVHTTP_REQ_POST, "/blocks/connect", ConnectedJson(chain.Hash(2), 2), 201},
        {EVHTTP_REQ_POST, "/blocks/connect", ConnectedJson(LowHash(3), 3), 201},
    }};
    const auto result{Verify(server, header, &chain.blocks[2])};
    BOOST_CHECK(result.status == node::CtamVerificationStatus::VALID);
    BOOST_CHECK_EQUAL(result.pow_hash.ToString(), LowHash(3));

    const auto requests{server.Requests()};
    BOOST_REQUIRE_EQUAL(requests.size(), 6U);
    BOOST_CHECK_EQUAL(ParseBody(requests[3].body)["header_hex"].get_str(),
                      HexStr(SerializeCtamHeader(chain.blocks[1].GetBlockHeader())));
    BOOST_CHECK_EQUAL(ParseBody(requests[4].body)["header_hex"].get_str(),
                      HexStr(SerializeCtamHeader(chain.blocks[2].GetBlockHeader())));
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(verify_refuses_a_lineage_the_server_hashes_differently)
{
    IndexChain chain;
    CBlockHeader header{Header()};
    header.hashPrevBlock = chain.hashes[2];
    header.nHeight = 3;

    MockCtamServer server{{
        {EVHTTP_REQ_POST, "/blocks/connect", RefusalJson("parent-not-connected"), 404},
        {EVHTTP_REQ_GET, "/blocks/" + chain.Hash(2) + "/context", RefusalJson("not-found"), 404},
        {EVHTTP_REQ_GET, "/blocks/" + chain.Hash(1) + "/context", ConnectedJson(chain.Hash(1), 1), 200},
        {EVHTTP_REQ_POST, "/blocks/connect", ConnectedJson(LowHash(0x99), 2), 201},
    }};
    // A server that derives another id for a block the node holds cannot tell
    // the node anything about the header: cannot tell, never invalid.
    const auto result{Verify(server, header, &chain.blocks[2])};
    BOOST_CHECK(result.status == node::CtamVerificationStatus::BACKEND_UNAVAILABLE);
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(solve_searches_ranges_then_connects_the_winner)
{
    CBlockHeader header{Header()};
    header.nNonce = 100;
    MockCtamServer server{{
        {EVHTTP_REQ_POST, "/mine", R"({"found":false})"},
        {EVHTTP_REQ_POST, "/mine", strprintf(R"({"found":true,"nonce":120,"header_hex":"%s","digest":"%s"})",
                                             std::string(BNG_HEADER_V2_SIZE * 2, '0'), LowHash(7))},
        {EVHTTP_REQ_POST, "/blocks/connect", ConnectedJson(LowHash(7), 1), 201},
    }};
    ArgsManager args;
    ConfigureArgs(args, server);
    uint64_t max_tries{1000};
    uint256 pow_hash;
    BOOST_REQUIRE(node::CtamMiningBackend{args}.SolveHeader(m_interrupt, header, max_tries, &pow_hash));
    BOOST_CHECK_EQUAL(header.nNonce, 120U);
    BOOST_CHECK_EQUAL(pow_hash.ToString(), LowHash(7));
    // 16 nonces in the first range, 5 of the second up to the winner.
    BOOST_CHECK_EQUAL(max_tries, 1000U - 16 - 5);

    const auto requests{server.Requests()};
    BOOST_REQUIRE_EQUAL(requests.size(), 3U);
    const UniValue first{ParseBody(requests[0].body)};
    BOOST_CHECK_EQUAL(first["nonce_start"].getInt<int>(), 100);
    BOOST_CHECK_EQUAL(first["nonce_end"].getInt<int>(), 115);
    BOOST_CHECK_EQUAL(ParseBody(requests[1].body)["nonce_start"].getInt<int>(), 116);
    BOOST_CHECK_EQUAL(ParseBody(requests[2].body)["header_hex"].get_str(), HexStr(SerializeCtamHeader(header)));
    BOOST_CHECK(!server.SawUnexpectedRequest());
}

BOOST_AUTO_TEST_CASE(solve_refuses_a_connect_that_disagrees_with_mine)
{
    CBlockHeader header{Header()};
    MockCtamServer server{{
        {EVHTTP_REQ_POST, "/mine", strprintf(R"({"found":true,"nonce":3,"header_hex":"%s","digest":"%s"})",
                                             std::string(BNG_HEADER_V2_SIZE * 2, '0'), LowHash(7))},
        {EVHTTP_REQ_POST, "/blocks/connect", ConnectedJson(LowHash(8), 1), 201},
    }};
    ArgsManager args;
    ConfigureArgs(args, server);
    uint64_t max_tries{100};
    BOOST_CHECK_THROW(node::CtamMiningBackend{args}.SolveHeader(m_interrupt, header, max_tries), std::runtime_error);
}

BOOST_AUTO_TEST_CASE(solve_stops_when_the_budget_runs_out_or_the_header_goes_stale)
{
    {
        CBlockHeader header{Header()};
        MockCtamServer server{{{EVHTTP_REQ_POST, "/mine", R"({"found":false})"}}};
        ArgsManager args;
        ConfigureArgs(args, server);
        uint64_t max_tries{10};
        BOOST_CHECK(!node::CtamMiningBackend{args}.SolveHeader(m_interrupt, header, max_tries));
        BOOST_CHECK_EQUAL(max_tries, 0U);
        BOOST_CHECK_EQUAL(ParseBody(server.Requests().at(0).body)["nonce_end"].getInt<int>(), 9);
    }
    {
        CBlockHeader header{Header()};
        MockCtamServer server{{}};
        ArgsManager args;
        ConfigureArgs(args, server);
        uint64_t max_tries{100};
        BOOST_CHECK(!node::CtamMiningBackend{args}.SolveHeader(m_interrupt, header, max_tries, nullptr, [] { return false; }));
        BOOST_CHECK(server.Requests().empty());
    }
}

BOOST_AUTO_TEST_SUITE_END()
