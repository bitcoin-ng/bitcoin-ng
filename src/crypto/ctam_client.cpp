// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <crypto/ctam_client.h>

#include <logging.h>
#include <support/events.h>
#include <univalue.h>
#include <util/strencodings.h>

#include <event2/buffer.h>
#include <event2/http.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {

struct HTTPReply {
    struct event_base* base{nullptr};
    int status{0};
    int error{-1};
    std::string body;
};

std::string HTTPErrorString(int code)
{
    switch (code) {
    case EVREQ_HTTP_TIMEOUT:
        return "timeout reached";
    case EVREQ_HTTP_EOF:
        return "EOF reached";
    case EVREQ_HTTP_INVALID_HEADER:
        return "error while reading header, or invalid header";
    case EVREQ_HTTP_BUFFER_ERROR:
        return "error encountered while reading or writing";
    case EVREQ_HTTP_REQUEST_CANCEL:
        return "request was canceled";
    case EVREQ_HTTP_DATA_TOO_LONG:
        return "response body is larger than allowed";
    default:
        return "unknown";
    }
}

void HTTPRequestDone(struct evhttp_request* req, void* ctx)
{
    auto* reply = static_cast<HTTPReply*>(ctx);
    if (req == nullptr) {
        reply->status = 0;
        // A persistent connection can keep the event base busy after a failed
        // request, so end the dispatch loop explicitly.
        if (reply->base != nullptr) event_base_loopbreak(reply->base);
        return;
    }

    reply->status = evhttp_request_get_response_code(req);
    if (auto* buf = evhttp_request_get_input_buffer(req)) {
        const std::size_t size = evbuffer_get_length(buf);
        if (const char* data = reinterpret_cast<const char*>(evbuffer_pullup(buf, size))) {
            reply->body = std::string(data, size);
        }
        evbuffer_drain(buf, size);
    }
    // Without Connection: close the idle keep-alive connection would keep the
    // event base dispatching; return control to the caller instead.
    if (reply->base != nullptr) event_base_loopbreak(reply->base);
}

void HTTPErrorCallback(enum evhttp_request_error err, void* ctx)
{
    static_cast<HTTPReply*>(ctx)->error = err;
}

struct ParsedURL {
    std::string host;
    uint16_t port{80};
    std::string target_prefix{"/"};
};

ParsedURL ParseHTTPURL(std::string_view base_url)
{
    constexpr std::string_view HTTP_PREFIX{"http://"};
    if (!base_url.starts_with(HTTP_PREFIX)) {
        throw std::runtime_error("CTAM REST URL must start with http://");
    }

    std::string_view remainder = base_url.substr(HTTP_PREFIX.size());
    const std::size_t slash = remainder.find('/');
    const std::string_view authority = remainder.substr(0, slash);
    std::string_view path = slash == std::string_view::npos ? std::string_view{} : remainder.substr(slash);

    ParsedURL parsed;
    if (!SplitHostPort(authority, parsed.port, parsed.host) || parsed.host.empty()) {
        throw std::runtime_error("Invalid CTAM REST URL host or port");
    }
    if (parsed.port == 0) {
        parsed.port = 80;
    }

    parsed.target_prefix = path.empty() ? "/" : std::string(path);
    if (!parsed.target_prefix.starts_with('/')) {
        parsed.target_prefix.insert(parsed.target_prefix.begin(), '/');
    }
    if (!parsed.target_prefix.ends_with('/')) {
        parsed.target_prefix.push_back('/');
    }

    return parsed;
}

std::string BuildTarget(std::string_view prefix, std::string_view path)
{
    if (!path.empty() && path.front() == '/') {
        path.remove_prefix(1);
    }
    std::string target(prefix);
    target.append(path);
    return target;
}

UniValue ParseJSONObject(std::string_view body)
{
    UniValue json;
    if (!json.read(std::string(body)) || !json.isObject()) {
        throw std::runtime_error("CTAM REST response is not a JSON object");
    }
    return json;
}

void ValidateDifficultyTriple(const CTAMDifficultyTriple& difficulty)
{
    if (difficulty.energy_difficulty == 0) {
        throw std::runtime_error("CTAM energy difficulty must be non-zero");
    }
    if (difficulty.major_ctam_difficulty_context_size < CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE) {
        throw std::runtime_error("CTAM major difficulty must be at least context_size 27 (~16 MiB)");
    }
    if (difficulty.minor_ctam_difficulty_rounds != CTAMDifficultyTriple::CONSENSUS_MINOR_ROUNDS) {
        throw std::runtime_error("CTAM minor difficulty must match the consensus round count");
    }
    if (difficulty.minor_ctam_difficulty_rounds > CTAMDifficultyTriple::MAX_MINOR_ROUNDS) {
        throw std::runtime_error("CTAM minor difficulty exceeds the SHA-256 round limit");
    }
}

void ValidateMiningInputs(std::span<const unsigned char> work_bytes,
                          uint32_t nonce_offset,
                          uint32_t nonce_start,
                          uint32_t nonce_end,
                          std::span<const unsigned char> initial_state)
{
    if (work_bytes.empty()) {
        throw std::runtime_error("CTAM mining requires non-empty work bytes");
    }
    if (initial_state.size() != 0 && initial_state.size() != CtamRestClient::OUTPUT_SIZE) {
        throw std::runtime_error("CTAM mining initial state must be empty or exactly 32 bytes");
    }
    if (nonce_offset > work_bytes.size() - sizeof(uint32_t)) {
        throw std::runtime_error("CTAM mining nonce offset must leave room for 4 nonce bytes inside the supplied work bytes");
    }
    if (nonce_end < nonce_start) {
        throw std::runtime_error("CTAM mining nonce_end must be greater than or equal to nonce_start");
    }
}

UniValue BuildMiningPayload(std::span<const unsigned char> work_bytes,
                            uint32_t nonce_offset,
                            uint32_t nonce_start,
                            uint32_t nonce_end,
                            const CTAMDifficultyTriple& difficulty,
                            std::span<const unsigned char> initial_state,
                            bool keep_branch)
{
    UniValue payload(UniValue::VOBJ);
    payload.pushKV("payload_hex", HexStr(work_bytes));
    payload.pushKV("nonce_offset", nonce_offset);
    payload.pushKV("nonce_start", nonce_start);
    payload.pushKV("nonce_end", nonce_end);
    payload.pushKV("energy_difficulty", difficulty.energy_difficulty);
    payload.pushKV("context_size_difficulty", difficulty.major_ctam_difficulty_context_size);
    payload.pushKV("injection_rounds_difficulty", difficulty.minor_ctam_difficulty_rounds);
    payload.pushKV("keep_branch", keep_branch);
    if (!initial_state.empty()) {
        payload.pushKV("initial_state_hex", HexStr(initial_state));
    }
    return payload;
}

int64_t RequireJSONInt(const UniValue& response, std::string_view field, std::string_view endpoint)
{
    const std::string field_name{field};
    if (!response.exists(field_name) || !response[field_name].isNum()) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " did not return numeric " + field_name);
    }
    return response[field_name].getInt<int64_t>();
}

uint32_t RequireJSONUInt32(const UniValue& response, std::string_view field, std::string_view endpoint)
{
    const int64_t value = RequireJSONInt(response, field, endpoint);
    if (value < 0 || value > std::numeric_limits<uint32_t>::max()) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " returned out-of-range " + std::string(field));
    }
    return static_cast<uint32_t>(value);
}

uint64_t RequireJSONUInt64(const UniValue& response, std::string_view field, std::string_view endpoint)
{
    const std::string field_name{field};
    if (!response.exists(field_name) || !response[field_name].isNum()) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " did not return numeric " + field_name);
    }
    try {
        return response[field_name].getInt<uint64_t>();
    } catch (const std::runtime_error&) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " returned out-of-range " + field_name);
    }
}

bool RequireJSONBool(const UniValue& response, std::string_view field, std::string_view endpoint)
{
    const std::string field_name{field};
    if (!response.exists(field_name) || !response[field_name].isBool()) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " did not return boolean " + field_name);
    }
    return response[field_name].get_bool();
}

std::string RequireJSONString(const UniValue& response, std::string_view field, std::string_view endpoint)
{
    const std::string field_name{field};
    if (!response.exists(field_name) || !response[field_name].isStr()) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " did not return string " + field_name);
    }
    return response[field_name].get_str();
}

//! Parse a CTAM trunk identity: 64 hex characters, either case on the wire.
//!
//! The version hint in the error matters. Against a pre-0.7.0 server this field
//! is a JSON number named `trunk_key`, so the failure is "you are talking to
//! the wrong CTAM" -- which a bare missing-field message does not convey, and
//! which is the first thing to check when a node will not start.
CtamTrunkHash RequireJSONTrunkHash(const UniValue& response, std::string_view field, std::string_view endpoint)
{
    const std::string field_name{field};
    if (!response.exists(field_name) || !response[field_name].isStr()) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " did not return string " + field_name +
                                 "; a CTAM server older than 0.7.0 cannot be used (CTAM-0008)");
    }
    const auto parsed{CtamTrunkHashFromHex(response[field_name].get_str())};
    if (!parsed) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " returned " + field_name +
                                 " that is not 64 hex characters");
    }
    return *parsed;
}

std::optional<CtamTrunkHash> ParseOptionalTrunkHash(const UniValue& response, std::string_view field, std::string_view endpoint)
{
    const std::string field_name{field};
    if (!response.exists(field_name) || response[field_name].isNull()) {
        return std::nullopt;
    }
    return RequireJSONTrunkHash(response, field, endpoint);
}

std::optional<uint64_t> ParseOptionalUInt64(const UniValue& response, std::string_view field, std::string_view endpoint)
{
    const std::string field_name{field};
    if (!response.exists(field_name) || response[field_name].isNull()) {
        return std::nullopt;
    }
    if (!response[field_name].isNum()) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " returned non-numeric " + field_name);
    }
    try {
        return response[field_name].getInt<uint64_t>();
    } catch (const std::runtime_error&) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " returned out-of-range " + field_name);
    }
}

std::optional<uint32_t> ParseOptionalUInt32(const UniValue& response, std::string_view field, std::string_view endpoint)
{
    const auto value{ParseOptionalUInt64(response, field, endpoint)};
    if (value && *value > std::numeric_limits<uint32_t>::max()) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " returned out-of-range " + std::string(field));
    }
    return value ? std::optional<uint32_t>{static_cast<uint32_t>(*value)} : std::nullopt;
}

std::optional<std::string> ParseOptionalString(const UniValue& response, std::string_view field, std::string_view endpoint)
{
    const std::string field_name{field};
    if (!response.exists(field_name) || response[field_name].isNull()) {
        return std::nullopt;
    }
    if (!response[field_name].isStr()) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " returned non-string " + field_name);
    }
    return response[field_name].get_str();
}

std::optional<std::array<unsigned char, CtamRestClient::OUTPUT_SIZE>> ParseOptionalDigest(const UniValue& response, std::string_view endpoint)
{
    if (!response.exists("digest_hex") || response["digest_hex"].isNull()) {
        return std::nullopt;
    }
    if (!response["digest_hex"].isStr()) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " returned a non-string digest_hex");
    }
    const auto digest = TryParseHex<unsigned char>(response["digest_hex"].get_str());
    if (!digest || digest->size() != CtamRestClient::OUTPUT_SIZE) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " returned an invalid digest");
    }
    std::array<unsigned char, CtamRestClient::OUTPUT_SIZE> digest_array;
    std::copy(digest->begin(), digest->end(), digest_array.begin());
    return digest_array;
}

std::optional<uint32_t> ParseOptionalNonce(const UniValue& response, std::string_view endpoint)
{
    if (!response.exists("winning_nonce") || response["winning_nonce"].isNull()) {
        return std::nullopt;
    }
    if (!response["winning_nonce"].isNum()) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " returned a non-numeric winning_nonce");
    }
    const int64_t winning_nonce = response["winning_nonce"].getInt<int64_t>();
    if (winning_nonce < 0 || winning_nonce > std::numeric_limits<uint32_t>::max()) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " returned an out-of-range winning_nonce");
    }
    return static_cast<uint32_t>(winning_nonce);
}

CtamRestClient::MiningJob ParseMiningJob(const UniValue& response, std::string_view endpoint)
{
    const uint32_t minor_rounds = RequireJSONUInt32(response, "injection_rounds_difficulty", endpoint);
    if (minor_rounds > CTAMDifficultyTriple::MAX_MINOR_ROUNDS) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " returned out-of-range injection_rounds_difficulty");
    }

    CtamRestClient::MiningJob job{
        .job_id = RequireJSONString(response, "job_id", endpoint),
        .status = RequireJSONString(response, "status", endpoint),
        .found = RequireJSONBool(response, "found", endpoint),
        .digest = ParseOptionalDigest(response, endpoint),
        .winning_nonce = ParseOptionalNonce(response, endpoint),
        .attempts = RequireJSONUInt64(response, "attempts", endpoint),
        .nonce_start = RequireJSONUInt32(response, "nonce_start", endpoint),
        .nonce_end = RequireJSONUInt32(response, "nonce_end", endpoint),
        .nonce_offset = RequireJSONUInt32(response, "nonce_offset", endpoint),
        .branch_key = RequireJSONUInt64(response, "branch_key", endpoint),
        .branch_kept = RequireJSONBool(response, "branch_kept", endpoint),
        .energy_difficulty = RequireJSONUInt32(response, "energy_difficulty", endpoint),
        .major_ctam_difficulty_context_size = RequireJSONUInt32(response, "context_size_difficulty", endpoint),
        .minor_ctam_difficulty_rounds = static_cast<uint8_t>(minor_rounds),
        .injection_rounds_difficulty = RequireJSONUInt32(response, "injection_rounds_difficulty", endpoint),
        .rounds = RequireJSONUInt32(response, "rounds", endpoint),
        .error = std::nullopt,
    };

    if (response.exists("error") && !response["error"].isNull()) {
        if (!response["error"].isStr()) {
            throw std::runtime_error("CTAM " + std::string(endpoint) + " returned a non-string error");
        }
        job.error = response["error"].get_str();
    }
    if (job.found && (!job.digest.has_value() || !job.winning_nonce.has_value())) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " reported a solution without digest or winning_nonce");
    }
    if (!job.found && (job.digest.has_value() || job.winning_nonce.has_value())) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " reported no solution but returned solution fields");
    }

    return job;
}

CtamRestClient::StatusResult ParseStatus(const UniValue& response, std::string_view endpoint)
{
    return {
        .ctam_version = RequireJSONString(response, "ctam_version", endpoint),
        .status = RequireJSONString(response, "status", endpoint),
        .context_size = RequireJSONUInt32(response, "context_size", endpoint),
        .backing_context_size = RequireJSONUInt32(response, "backing_context_size", endpoint),
        .required_backing_context_size = RequireJSONUInt32(response, "required_backing_context_size", endpoint),
        .trunk_hash = RequireJSONTrunkHash(response, "trunk_hash", endpoint),
        .bng_height = ParseOptionalUInt64(response, "bng_height", endpoint),
        .bng_block_hash = ParseOptionalString(response, "bng_block_hash", endpoint),
        .branch_count = RequireJSONUInt64(response, "branch_count", endpoint),
        .rewind_depth = RequireJSONUInt64(response, "rewind_depth", endpoint),
        .rewind_usable_depth = RequireJSONUInt64(response, "rewind_usable_depth", endpoint),
        .rewind_oldest_height = ParseOptionalUInt64(response, "rewind_oldest_height", endpoint),
        .rewind_oldest_block_hash = ParseOptionalString(response, "rewind_oldest_block_hash", endpoint),
        .rewind_oldest_context_size = ParseOptionalUInt32(response, "rewind_oldest_context_size", endpoint),
        .pending_context_resizes = RequireJSONUInt64(response, "pending_context_resizes", endpoint),
        .min_context_size = RequireJSONUInt32(response, "min_context_size", endpoint),
        .resize_mode = RequireJSONString(response, "resize_mode", endpoint),
        .resize_seed_blob_sha256 = RequireJSONString(response, "resize_seed_blob_sha256", endpoint),
        .seed_empty_trunk = RequireJSONBool(response, "seed_empty_trunk", endpoint),
        .resize_seed_blob_size_bytes = RequireJSONUInt64(response, "resize_seed_blob_size_bytes", endpoint),
        .persisted_height = ParseOptionalUInt64(response, "persisted_height", endpoint),
        .persisted_block_hash = ParseOptionalString(response, "persisted_block_hash", endpoint),
        .state_in_sync = RequireJSONBool(response, "state_in_sync", endpoint),
    };
}

CtamRestClient::BranchInfo ParseBranchInfo(const UniValue& response, std::string_view endpoint)
{
    if (!response.exists("rewind")) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " did not return rewind");
    }
    return {
        .key = RequireJSONUInt64(response, "key", endpoint),
        .name = ParseOptionalString(response, "name", endpoint),
        .parent_trunk_hash = RequireJSONTrunkHash(response, "parent_trunk_hash", endpoint),
        .context_size = RequireJSONUInt32(response, "context_size", endpoint),
        .orphan = RequireJSONBool(response, "orphan", endpoint),
        .cxor_count = RequireJSONUInt64(response, "cxor_count", endpoint),
        .overlay_entries = RequireJSONUInt64(response, "overlay_entries", endpoint),
        .last_ctx_seed = ParseOptionalUInt64(response, "last_ctx_seed", endpoint),
        .rewound = !response["rewind"].isNull(),
    };
}

CtamRestClient::CtaSha256Result ParseCtaSha256Result(const UniValue& response, std::string_view endpoint)
{
    const auto digest = ParseOptionalDigest(response, endpoint);
    if (!digest) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " did not return digest_hex");
    }

    return {
        .digest = *digest,
        .branch_key = RequireJSONUInt64(response, "branch_key", endpoint),
        .branch_kept = RequireJSONBool(response, "branch_kept", endpoint),
        .injection_rounds_difficulty = RequireJSONUInt32(response, "injection_rounds_difficulty", endpoint),
        .rounds = RequireJSONUInt32(response, "rounds", endpoint),
    };
}

} // namespace

CtamRestError::CtamRestError(std::string message, int error)
    : std::runtime_error{std::move(message)}, m_error{error}
{
}

CtamRestError::CtamRestError(std::string message, int http_status, std::string problem_code)
    : std::runtime_error{std::move(message)}, m_http_status{http_status}, m_problem_code{std::move(problem_code)}
{
}

bool CtamRestError::IsTimeout() const
{
    return m_error == EVREQ_HTTP_TIMEOUT;
}

bool CtamRestClient::MiningJob::IsTerminal() const
{
    return status == "completed" || status == "stopped" || status == "failed";
}

//! Persistent HTTP/1.1 transport session: the event base and connection are
//! reused across requests until an error makes reuse unsafe (see GIP-0004
//! persistent-http-transport).
struct CtamRestClient::Transport {
    raii_event_base base;
    raii_evhttp_connection connection;
};

CtamRestClient::CtamRestClient(const CTAMClientOptions& options)
    : m_timeout_ms{options.timeout_ms}
{
    if (m_timeout_ms <= 0) {
        throw std::runtime_error("CTAM timeout must be greater than zero milliseconds");
    }

    const ParsedURL parsed = ParseHTTPURL(options.base_url);
    m_host = parsed.host;
    m_port = parsed.port;
    m_target_prefix = parsed.target_prefix;
}

CtamRestClient::~CtamRestClient() = default;

std::shared_ptr<CtamRestClient> GetSharedCtamRestClient(const CTAMClientOptions& options)
{
    static std::mutex clients_mutex;
    static std::map<std::pair<std::string, int>, std::weak_ptr<CtamRestClient>> clients;

    std::lock_guard lock{clients_mutex};
    const auto key{std::make_pair(options.base_url, options.timeout_ms)};
    if (const auto existing{clients[key].lock()}) return existing;
    auto client{std::make_shared<CtamRestClient>(options)};
    clients[key] = client;
    return client;
}

CtamRestClient::Transport& CtamRestClient::EnsureTransport() const
{
    if (!m_transport) {
        auto transport = std::make_unique<Transport>();
        transport->base = obtain_event_base();
        transport->connection = obtain_evhttp_connection_base(transport->base.get(), m_host, m_port);
        // libevent's integer timeout rounds sub-second values up to one full
        // second. -ctamtimeoutms is the hard bound on a validation round-trip,
        // including while cs_main is held, so preserve its millisecond
        // resolution instead of silently widening that lock window.
        const timeval timeout{
            .tv_sec = m_timeout_ms / 1000,
            .tv_usec = (m_timeout_ms % 1000) * 1000,
        };
        evhttp_connection_set_timeout_tv(transport->connection.get(), &timeout);
        m_transport = std::move(transport);
        LogDebug(BCLog::CTAM, "CTAM REST transport session created for %s:%u\n", m_host, m_port);
    }
    return *m_transport;
}

void CtamRestClient::ResetTransport() const
{
    if (m_transport) {
        LogDebug(BCLog::CTAM, "CTAM REST transport session to %s:%u discarded\n", m_host, m_port);
        m_transport.reset();
    }
}

UniValue CtamRestClient::RequestOnce(int method, const std::string& target, std::string_view body) const
{
    Transport& transport = EnsureTransport();

    HTTPReply response;
    response.base = transport.base.get();
    raii_evhttp_request request = obtain_evhttp_request(HTTPRequestDone, &response);
    if (request == nullptr) {
        throw std::runtime_error("Failed to create CTAM REST request");
    }

    evhttp_request_set_error_cb(request.get(), HTTPErrorCallback);

    if (auto* headers = evhttp_request_get_output_headers(request.get())) {
        evhttp_add_header(headers, "Host", m_host.c_str());
        if (method == EVHTTP_REQ_POST) {
            evhttp_add_header(headers, "Content-Type", "application/json");
        }
    }

    if (!body.empty()) {
        if (auto* output = evhttp_request_get_output_buffer(request.get())) {
            evbuffer_add(output, body.data(), body.size());
        }
    }

    if (evhttp_make_request(transport.connection.get(), request.get(), static_cast<evhttp_cmd_type>(method), target.c_str()) != 0) {
        ResetTransport();
        throw std::runtime_error("Failed to dispatch CTAM REST request");
    }
    request.release();
    event_base_dispatch(transport.base.get());

    if (response.status == 0) {
        // Connect failure, timeout, EOF, or a framing error: the connection
        // state is unknown, so it must not carry another request.
        ResetTransport();
        throw CtamRestError{"Could not connect to CTAM REST service at " + m_host + ":" + std::to_string(m_port) +
                                " (" + HTTPErrorString(response.error) + ")",
                            response.error};
    }
    if (response.status != HTTP_OK) {
        std::string code;
        std::string detail;
        try {
            const UniValue problem{ParseJSONObject(response.body)};
            if (problem.exists("code") && problem["code"].isStr()) code = problem["code"].get_str();
            if (problem.exists("detail") && problem["detail"].isStr()) detail = problem["detail"].get_str();
        } catch (...) {
            // Framework-level errors are not guaranteed to be RFC 7807.
        }
        std::string message{"CTAM REST endpoint returned HTTP " + std::to_string(response.status)};
        if (!code.empty()) message += " (" + code + ")";
        if (!detail.empty()) message += ": " + detail;
        throw CtamRestError{std::move(message), response.status, std::move(code)};
    }

    try {
        return ParseJSONObject(response.body);
    } catch (...) {
        // A malformed response body means the byte stream cannot be trusted.
        ResetTransport();
        throw;
    }
}

UniValue CtamRestClient::RequestJSON(int method, std::string_view path, std::string_view body) const
{
    std::lock_guard lock{m_transport_mutex};

    const std::string target = BuildTarget(m_target_prefix, path);
    const bool reused_connection = m_transport != nullptr;
    try {
        return RequestOnce(method, target, body);
    } catch (const CtamRestError& e) {
        // The server may close an idle keep-alive connection at any time; a
        // request written to such a connection fails without ever reaching
        // CTAM. Reconnect and retry exactly once, but only for idempotent
        // GETs: a state-changing POST must not be duplicated after an
        // ambiguous failure, and a timeout means the request may still be in
        // flight server-side.
        if (method != EVHTTP_REQ_GET || !reused_connection || e.IsTimeout() || e.HttpStatus() != 0) {
            throw;
        }
        LogDebug(BCLog::CTAM, "CTAM REST GET %s failed on a reused connection (%s); reconnecting for one retry\n", target, e.what());
        return RequestOnce(method, target, body);
    }
}

UniValue CtamRestClient::Health() const
{
    return RequestJSON(EVHTTP_REQ_GET, "health");
}

CtamRestClient::StatusResult CtamRestClient::Status() const
{
    return ParseStatus(RequestJSON(EVHTTP_REQ_GET, "status"), "/status");
}

CtamRestClient::CtaSha256Result CtamRestClient::PostCtaSha256Message(std::span<const unsigned char> message,
                                                                    const CTAMDifficultyTriple& difficulty,
                                                                    bool keep_branch,
                                                                    std::optional<uint64_t> clone_from,
                                                                    std::optional<uint64_t> expected_trunk_height,
                                                                    std::optional<std::string_view> expected_trunk_block_hash) const
{
    ValidateDifficultyTriple(difficulty);
    if (expected_trunk_height.has_value() != expected_trunk_block_hash.has_value()) {
        throw std::runtime_error("CTAM CTA-SHA256 trunk preconditions must be provided together");
    }
    if (expected_trunk_block_hash && expected_trunk_block_hash->size() != 64) {
        throw std::runtime_error("CTAM CTA-SHA256 requires a 64-character expected trunk block hash");
    }

    UniValue payload(UniValue::VOBJ);
    payload.pushKV("payload_hex", HexStr(message));
    payload.pushKV("energy_difficulty", difficulty.energy_difficulty);
    payload.pushKV("context_size_difficulty", difficulty.major_ctam_difficulty_context_size);
    payload.pushKV("injection_rounds_difficulty", difficulty.minor_ctam_difficulty_rounds);
    payload.pushKV("keep_branch", keep_branch);
    if (clone_from) payload.pushKV("clone_from", *clone_from);
    if (expected_trunk_height) {
        payload.pushKV("expect_height", *expected_trunk_height);
        payload.pushKV("expect_block_hash", std::string{*expected_trunk_block_hash});
    }

    const UniValue response = RequestJSON(EVHTTP_REQ_POST, "crypto/cta_sha256", payload.write());
    CtaSha256Result result = ParseCtaSha256Result(response, "/crypto/cta_sha256");
    if (result.injection_rounds_difficulty != difficulty.minor_ctam_difficulty_rounds) {
        throw std::runtime_error("CTAM /crypto/cta_sha256 returned injection_rounds_difficulty metadata that does not match the request");
    }

    return result;
}

std::array<unsigned char, CtamRestClient::OUTPUT_SIZE> CtamRestClient::CTA_SHA256(std::span<const unsigned char> message, const CTAMDifficultyTriple& difficulty, bool keep_branch) const
{
    return PostCtaSha256Message(message, difficulty, keep_branch).digest;
}

CtamRestClient::CtaSha256Result CtamRestClient::PostCtaSha256MessageKeepBranch(std::span<const unsigned char> message, const CTAMDifficultyTriple& difficulty) const
{
    CtaSha256Result result = PostCtaSha256Message(message, difficulty, /*keep_branch=*/true);
    if (!result.branch_kept) {
        throw std::runtime_error("CTAM /crypto/cta_sha256 did not keep the replay branch");
    }
    return result;
}

uint64_t CtamRestClient::CreateBranch(std::optional<uint64_t> expected_trunk_height,
                                      std::optional<std::string_view> expected_trunk_block_hash) const
{
    if (expected_trunk_height.has_value() != expected_trunk_block_hash.has_value()) {
        throw std::runtime_error("CTAM branch trunk preconditions must be provided together");
    }
    if (expected_trunk_block_hash && expected_trunk_block_hash->size() != 64) {
        throw std::runtime_error("CTAM branch creation requires a 64-character expected trunk block hash");
    }

    UniValue payload(UniValue::VOBJ);
    if (expected_trunk_height) {
        payload.pushKV("expect_height", *expected_trunk_height);
        payload.pushKV("expect_block_hash", std::string{*expected_trunk_block_hash});
    }
    const UniValue response{RequestJSON(EVHTTP_REQ_POST, "branches", payload.write())};
    return RequireJSONUInt64(response, "new_branch_key", "/branches");
}

std::vector<CtamRestClient::BranchInfo> CtamRestClient::ListBranches() const
{
    const UniValue response{RequestJSON(EVHTTP_REQ_GET, "branches")};
    if (!response.exists("branches") || !response["branches"].isArray()) {
        throw std::runtime_error("CTAM /branches did not return an array of branches");
    }
    std::vector<BranchInfo> branches;
    branches.reserve(response["branches"].size());
    for (const UniValue& branch : response["branches"].getValues()) {
        if (!branch.isObject()) throw std::runtime_error("CTAM /branches returned a non-object branch");
        branches.push_back(ParseBranchInfo(branch, "/branches"));
    }
    return branches;
}

CtamRestClient::BranchInfo CtamRestClient::GetBranch(uint64_t branch_key) const
{
    if (branch_key == 0) throw std::runtime_error("CTAM branch query requires a non-zero branch key");
    return ParseBranchInfo(RequestJSON(EVHTTP_REQ_GET, "branches/" + std::to_string(branch_key)),
                           "/branches/{branch_key}");
}

uint64_t CtamRestClient::CloneBranch(uint64_t branch_key, std::optional<std::string_view> name) const
{
    if (branch_key == 0) throw std::runtime_error("CTAM branch clone requires a non-zero branch key");
    UniValue payload(UniValue::VOBJ);
    if (name) payload.pushKV("name", std::string{*name});
    const UniValue response{RequestJSON(EVHTTP_REQ_POST, "branches/" + std::to_string(branch_key) + "/clone", payload.write())};
    return RequireJSONUInt64(response, "new_branch_key", "/branches/{branch_key}/clone");
}

CtamRestClient::DeleteBranchResult CtamRestClient::DeleteBranch(uint64_t branch_key) const
{
    if (branch_key == 0) throw std::runtime_error("CTAM branch release requires a non-zero branch key");
    const UniValue response{RequestJSON(EVHTTP_REQ_DELETE, "branches/" + std::to_string(branch_key))};
    return {
        .status = RequireJSONString(response, "status", "/branches/{branch_key}"),
        .branch_key = RequireJSONUInt64(response, "branch_key", "/branches/{branch_key}"),
    };
}

CtamRestClient::DeleteBranchesResult CtamRestClient::DeleteBranches() const
{
    const UniValue response{RequestJSON(EVHTTP_REQ_DELETE, "branches")};
    return {
        .status = RequireJSONString(response, "status", "/branches"),
        .deleted = RequireJSONUInt64(response, "deleted", "/branches"),
    };
}

CtamRestClient::RewindBranchResult CtamRestClient::RewindBranch(
    uint64_t branch_key,
    uint64_t tip_height, std::string_view tip_block_hash, uint32_t tip_context_size,
    uint64_t back_to_height, std::string_view back_to_block_hash, uint32_t back_to_context_size,
    std::optional<uint64_t> num_of_commits) const
{
    if (branch_key == 0) throw std::runtime_error("CTAM branch rewind requires a non-zero branch key");
    if (tip_block_hash.size() != 64 || back_to_block_hash.size() != 64) {
        throw std::runtime_error("CTAM branch rewind requires 64-character BNG block hashes");
    }
    if (tip_context_size < CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE ||
        back_to_context_size < CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE) {
        throw std::runtime_error("CTAM branch rewind context-size assertions are below the BNG consensus minimum");
    }
    if (back_to_height >= tip_height) {
        throw std::runtime_error("CTAM branch rewind target must be below the current tip height");
    }
    if (num_of_commits && *num_of_commits != tip_height - back_to_height) {
        throw std::runtime_error("CTAM branch rewind num_of_commits must equal tip_height - back_to_height");
    }

    UniValue payload(UniValue::VOBJ);
    payload.pushKV("tip_height", tip_height);
    payload.pushKV("tip_block_hash", std::string{tip_block_hash});
    payload.pushKV("tip_context_size", tip_context_size);
    payload.pushKV("back_to_height", back_to_height);
    payload.pushKV("back_to_block_hash", std::string{back_to_block_hash});
    payload.pushKV("back_to_context_size", back_to_context_size);
    if (num_of_commits) payload.pushKV("num_of_commits", *num_of_commits);

    const UniValue response{RequestJSON(EVHTTP_REQ_POST, "branches/" + std::to_string(branch_key) + "/rewind", payload.write())};
    return {
        .status = RequireJSONString(response, "status", "/branches/{branch_key}/rewind"),
        .branch_key = RequireJSONUInt64(response, "branch_key", "/branches/{branch_key}/rewind"),
        .tip_height = RequireJSONUInt64(response, "tip_height", "/branches/{branch_key}/rewind"),
        .tip_block_hash = RequireJSONString(response, "tip_block_hash", "/branches/{branch_key}/rewind"),
        .back_to_height = RequireJSONUInt64(response, "back_to_height", "/branches/{branch_key}/rewind"),
        .back_to_block_hash = RequireJSONString(response, "back_to_block_hash", "/branches/{branch_key}/rewind"),
        .num_of_commits = RequireJSONUInt64(response, "num_of_commits", "/branches/{branch_key}/rewind"),
        .overlay_entries = RequireJSONUInt64(response, "overlay_entries", "/branches/{branch_key}/rewind"),
        .ctx_seed = RequireJSONUInt64(response, "ctx_seed", "/branches/{branch_key}/rewind"),
        .context_size = RequireJSONUInt32(response, "context_size", "/branches/{branch_key}/rewind"),
        .rewind_depth = RequireJSONUInt64(response, "rewind_depth", "/branches/{branch_key}/rewind"),
    };
}

CtamRestClient::CommitBranchResult CtamRestClient::CommitBranch(uint64_t branch_key, uint64_t bng_height, std::string_view bng_block_hash) const
{
    if (branch_key == 0) {
        throw std::runtime_error("CTAM branch commit requires a non-zero branch key");
    }
    if (bng_block_hash.size() != 64) {
        throw std::runtime_error("CTAM branch commit requires a 64-character BNG block hash");
    }

    UniValue payload(UniValue::VOBJ);
    payload.pushKV("bng_height", bng_height);
    payload.pushKV("bng_block_hash", std::string{bng_block_hash});

    const UniValue response = RequestJSON(EVHTTP_REQ_POST, "branches/" + std::to_string(branch_key) + "/commit", payload.write());
    return {
        .status = RequireJSONString(response, "status", "/branches/{branch_key}/commit"),
    };
}

CtamRestClient::CommitBranchResult CtamRestClient::CommitBranch(uint64_t branch_key) const
{
    if (branch_key == 0) {
        throw std::runtime_error("CTAM branch commit requires a non-zero branch key");
    }

    const UniValue response = RequestJSON(EVHTTP_REQ_POST, "branches/" + std::to_string(branch_key) + "/commit", "{}");
    return {
        .status = RequireJSONString(response, "status", "/branches/{branch_key}/commit"),
    };
}

CtamRestClient::ResetResult CtamRestClient::AdminReset(uint32_t context_size, bool persist) const
{
    if (context_size < CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE) {
        throw std::runtime_error("CTAM reset context_size is below the BNG consensus minimum");
    }
    if (context_size > CTAMDifficultyTriple::MAX_MAJOR_CONTEXT_SIZE) {
        throw std::runtime_error("CTAM reset context_size is above the daemon ceiling");
    }

    UniValue payload(UniValue::VOBJ);
    payload.pushKV("context_size", context_size);
    payload.pushKV("bng_height", UniValue{UniValue::VNULL});
    payload.pushKV("bng_block_hash", UniValue{UniValue::VNULL});
    payload.pushKV("persist", persist);

    const UniValue response = RequestJSON(EVHTTP_REQ_POST, "admin/reset", payload.write());
    return {
        .status = RequireJSONString(response, "status", "/admin/reset"),
        .context_size = RequireJSONUInt32(response, "context_size", "/admin/reset"),
        .trunk_hash = RequireJSONTrunkHash(response, "trunk_hash", "/admin/reset"),
        .bng_height = ParseOptionalUInt64(response, "bng_height", "/admin/reset"),
        .bng_block_hash = ParseOptionalString(response, "bng_block_hash", "/admin/reset"),
        .branch_count = RequireJSONUInt64(response, "branch_count", "/admin/reset"),
        .persisted = RequireJSONBool(response, "persisted", "/admin/reset"),
        .state_in_sync = RequireJSONBool(response, "state_in_sync", "/admin/reset"),
    };
}

CtamRestClient::ResizeContextResult CtamRestClient::AdminResizeContext(uint32_t context_size) const
{
    if (context_size < CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE) {
        throw std::runtime_error("CTAM resize context_size is below the BNG consensus minimum");
    }
    if (context_size > CTAMDifficultyTriple::MAX_MAJOR_CONTEXT_SIZE) {
        throw std::runtime_error("CTAM resize context_size is above the daemon ceiling");
    }

    UniValue payload(UniValue::VOBJ);
    payload.pushKV("context_size", context_size);

    const UniValue response = RequestJSON(EVHTTP_REQ_POST, "admin/context-size", payload.write());
    const ResizeContextResult result{
        .old_context_size = RequireJSONUInt32(response, "old", "/admin/context-size"),
        .new_context_size = RequireJSONUInt32(response, "new", "/admin/context-size"),
        .old_backing_context_size = RequireJSONUInt32(response, "old_backing_context_size", "/admin/context-size"),
        .new_backing_context_size = RequireJSONUInt32(response, "new_backing_context_size", "/admin/context-size"),
    };
    if (result.new_context_size != context_size) {
        throw std::runtime_error(strprintf("CTAM /admin/context-size resized to %u instead of the requested %u", result.new_context_size, context_size));
    }
    return result;
}

CtamRestClient::StatusResult CtamRestClient::EnsureContextSize(uint32_t context_size) const
{
    StatusResult status = Status();
    if (status.context_size == context_size) {
        return status;
    }

    const ResizeContextResult resize = AdminResizeContext(context_size);
    LogInfo("CTAM context_size resized %u -> %u\n", resize.old_context_size, resize.new_context_size);
    status = Status();
    if (status.context_size != context_size) {
        throw std::runtime_error(strprintf("CTAM context_size %u after resize does not match requested %u", status.context_size, context_size));
    }
    return status;
}

CtamRestClient::RewindBranchResult CtamRestClient::Rewind(
    uint64_t tip_height, std::string_view tip_block_hash, uint32_t tip_context_size,
    uint64_t back_to_height, std::string_view back_to_block_hash, uint32_t back_to_context_size,
    std::optional<uint64_t> num_of_commits) const
{
    const uint64_t branch_key{CreateBranch(tip_height, tip_block_hash)};
    try {
        RewindBranchResult result{RewindBranch(branch_key,
                                               tip_height, tip_block_hash, tip_context_size,
                                               back_to_height, back_to_block_hash, back_to_context_size,
                                               num_of_commits)};
        const auto commit{CommitBranch(branch_key)};
        if (commit.status != "committed") {
            throw std::runtime_error("CTAM pure-pop rewind commit failed with status: " + commit.status);
        }
        if (!Status().state_in_sync) {
            throw std::runtime_error("CTAM pure-pop rewind committed live state but persistence is out of sync");
        }
        return result;
    } catch (...) {
        try {
            DeleteBranch(branch_key);
        } catch (...) {
            // Preserve the original failure. Reconciliation may clear a
            // leftover verification/rewind branch.
        }
        throw;
    }
}

CtamRestClient::SaveStateResult CtamRestClient::AdminSaveState(bool fsync) const
{
    UniValue payload(UniValue::VOBJ);
    payload.pushKV("fsync", fsync);
    const UniValue response{RequestJSON(EVHTTP_REQ_POST, "admin/state/save", payload.write())};
    return {
        .status = RequireJSONString(response, "status", "/admin/state/save"),
        .generation = RequireJSONUInt64(response, "generation", "/admin/state/save"),
        .context_size = RequireJSONUInt32(response, "context_size", "/admin/state/save"),
        .trunk_hash = RequireJSONTrunkHash(response, "trunk_hash", "/admin/state/save"),
        .checkpoint_height = ParseOptionalUInt64(response, "checkpoint_height", "/admin/state/save"),
        .checkpoint_block_hash = ParseOptionalString(response, "checkpoint_block_hash", "/admin/state/save"),
        .bytes_written = RequireJSONUInt64(response, "bytes_written", "/admin/state/save"),
        .fsync = RequireJSONBool(response, "fsync", "/admin/state/save"),
    };
}

CtamRestClient::StateInfoResult CtamRestClient::AdminState() const
{
    const UniValue response{RequestJSON(EVHTTP_REQ_GET, "admin/state")};
    return {
        .present = RequireJSONBool(response, "present", "/admin/state"),
        .state_path = RequireJSONString(response, "state_path", "/admin/state"),
        .format_version = ParseOptionalUInt64(response, "format_version", "/admin/state"),
        .generation = ParseOptionalUInt64(response, "generation", "/admin/state"),
        .context_size = ParseOptionalUInt32(response, "context_size", "/admin/state"),
        .trunk_hash = ParseOptionalTrunkHash(response, "trunk_hash", "/admin/state"),
        .checkpoint_height = ParseOptionalUInt64(response, "checkpoint_height", "/admin/state"),
        .checkpoint_block_hash = ParseOptionalString(response, "checkpoint_block_hash", "/admin/state"),
        .branch_count = ParseOptionalUInt64(response, "branch_count", "/admin/state"),
        .rewind_depth = ParseOptionalUInt64(response, "rewind_depth", "/admin/state"),
        .bytes_on_disk = RequireJSONUInt64(response, "bytes_on_disk", "/admin/state"),
        .modified_unix = ParseOptionalUInt64(response, "modified_unix", "/admin/state"),
        .in_sync = RequireJSONBool(response, "in_sync", "/admin/state"),
        .last_save_error = ParseOptionalString(response, "last_save_error", "/admin/state"),
    };
}

CtamRestClient::LoadStateResult CtamRestClient::AdminLoadState(
    std::optional<std::string_view> path,
    std::optional<uint64_t> expected_checkpoint_height,
    std::optional<std::string_view> expected_checkpoint_block_hash,
    bool force) const
{
    if (expected_checkpoint_height.has_value() != expected_checkpoint_block_hash.has_value()) {
        throw std::runtime_error("CTAM state-load checkpoint preconditions must be provided together");
    }
    if (expected_checkpoint_block_hash && expected_checkpoint_block_hash->size() != 64) {
        throw std::runtime_error("CTAM state load requires a 64-character expected block hash");
    }
    UniValue payload(UniValue::VOBJ);
    if (path) payload.pushKV("path", std::string{*path});
    if (expected_checkpoint_height) {
        payload.pushKV("expect_height", *expected_checkpoint_height);
        payload.pushKV("expect_block_hash", std::string{*expected_checkpoint_block_hash});
    }
    payload.pushKV("force", force);

    const UniValue response{RequestJSON(EVHTTP_REQ_POST, "admin/state/load", payload.write())};
    return {
        .status = RequireJSONString(response, "status", "/admin/state/load"),
        .source_path = RequireJSONString(response, "source_path", "/admin/state/load"),
        .old_context_size = RequireJSONUInt32(response, "old_context_size", "/admin/state/load"),
        .new_context_size = RequireJSONUInt32(response, "new_context_size", "/admin/state/load"),
        .context_size_changed = RequireJSONBool(response, "context_size_changed", "/admin/state/load"),
        .old_height = ParseOptionalUInt64(response, "old_height", "/admin/state/load"),
        .new_height = ParseOptionalUInt64(response, "new_height", "/admin/state/load"),
        .old_block_hash = ParseOptionalString(response, "old_block_hash", "/admin/state/load"),
        .new_block_hash = ParseOptionalString(response, "new_block_hash", "/admin/state/load"),
        .trunk_hash = RequireJSONTrunkHash(response, "trunk_hash", "/admin/state/load"),
        .branch_count = RequireJSONUInt64(response, "branch_count", "/admin/state/load"),
        .rewind_depth = RequireJSONUInt64(response, "rewind_depth", "/admin/state/load"),
        .generation = RequireJSONUInt64(response, "generation", "/admin/state/load"),
    };
}

CtamRestClient::StatusResult CtamRestClient::ReplayAndCommitRun(std::span<const CtamReplayStep> run,
                                                                const ReplayStepObserver& observe_step) const
{
    StatusResult status = Status();
    if (run.empty()) {
        return status;
    }

    uint32_t live_context_size{status.context_size};
    const size_t granular_tail_start{
        run.size() > MAX_REPLAY_SEGMENT_BLOCKS ? run.size() - MAX_REPLAY_SEGMENT_BLOCKS : 0};
    size_t begin{0};
    while (begin < run.size()) {
        const uint32_t segment_context{run[begin].difficulty.major_ctam_difficulty_context_size};
        size_t end{begin + 1};
        const size_t segment_limit{
            begin < granular_tail_start
                ? std::min(granular_tail_start, begin + MAX_REPLAY_SEGMENT_BLOCKS)
                : begin + 1};
        while (end < segment_limit &&
               !run[end].starts_new_epoch &&
               run[end].difficulty.major_ctam_difficulty_context_size == segment_context) {
            ++end;
        }

        if (segment_context != live_context_size) {
            if (status.pending_context_resizes != 0) {
                throw std::runtime_error(
                    "CTAM replay cannot stack a context resize onto an unattached transition");
            }
            const auto resize = AdminResizeContext(segment_context);
            live_context_size = resize.new_context_size;
        }

        uint64_t branch_key{0};
        try {
            for (size_t i{begin}; i < end; ++i) {
                const CtamReplayStep& step{run[i]};
                const auto branch{PostCtaSha256Message(
                    step.work_bytes, step.difficulty, /*keep_branch=*/true,
                    branch_key == 0 ? std::nullopt : std::optional<uint64_t>{branch_key})};
                if (!branch.branch_kept || branch.branch_key == 0) {
                    throw std::runtime_error(strprintf("CTAM replay for BNG height %u did not retain a branch", step.bng_height));
                }
                if (branch_key != 0) DeleteBranch(branch_key);
                branch_key = branch.branch_key;
                // After the retained branch has been recorded, so a throw from
                // here still releases it through the catch below.
                if (observe_step) observe_step(step, branch.digest);
            }

            const CtamReplayStep& checkpoint{run[end - 1]};
            const auto commit{CommitBranch(branch_key, checkpoint.bng_height, checkpoint.bng_block_hash)};
            if (commit.status != "committed") {
                throw std::runtime_error(strprintf("CTAM commit for BNG height %u failed with status: %s",
                                                   checkpoint.bng_height, commit.status));
            }

            // A resize is prepared against the segment's parent and must be
            // consumed by this exact checkpoint, never by a later segment.
            status = Status();
            if (!status.bng_height || *status.bng_height != checkpoint.bng_height ||
                !status.bng_block_hash || *status.bng_block_hash != checkpoint.bng_block_hash ||
                status.context_size != segment_context ||
                status.pending_context_resizes != 0) {
                throw std::runtime_error(strprintf(
                    "CTAM replay commit for BNG height %u did not consume its context transition at the intended checkpoint",
                    checkpoint.bng_height));
            }
            if (!status.state_in_sync) {
                throw std::runtime_error("CTAM replay committed live state but persistence is out of sync");
            }
        } catch (...) {
            if (branch_key != 0) {
                try { DeleteBranch(branch_key); } catch (...) {}
            }
            throw;
        }
        begin = end;
    }

    return status;
}

bool CtamStatusIsAtInitialState(const CtamRestClient::StatusResult& status, std::string_view s0_tag)
{
    const auto blob_digest{CtamTrunkHashFromHex(status.resize_seed_blob_sha256)};
    if (!blob_digest) return false;
    return status.trunk_hash ==
           ComputeCtamS0(s0_tag, status.context_size, *blob_digest, status.seed_empty_trunk);
}

CtamChainRebuild::CtamChainRebuild(const CtamRestClient& client, uint64_t base_height, std::string base_hash)
    : m_client{client}, m_tip_height{base_height}, m_tip_hash{std::move(base_hash)}
{
    const auto status{m_client.Status()};
    if (status.status != "running") {
        throw std::runtime_error("CTAM chain rebuild requires a running daemon");
    }
    if (base_height == 0) {
        // Genesis is uncommitted, so BNG height 0's trunk state is S0, and S0
        // carries no BNG metadata -- there is nothing to compare m_tip_hash
        // against here. (That genesis *should* be committed, making this an
        // ordinary height, is spec/08-genesis-and-height-zero.md §7.)
        if (!CtamStatusIsAtInitialState(status) || status.bng_height || status.bng_block_hash) {
            throw std::runtime_error(
                "CTAM chain rebuild from BNG height 0 requires the CTAM server's initial trunk state");
        }
    } else if (!status.bng_height || *status.bng_height != base_height ||
               !status.bng_block_hash || *status.bng_block_hash != m_tip_hash) {
        throw std::runtime_error(strprintf(
            "CTAM chain rebuild base is BNG height %u (%s) but the trunk sits elsewhere",
            base_height, m_tip_hash));
    }
    m_live_context_size = status.context_size;
}

CtamChainRebuild::~CtamChainRebuild()
{
    // Never commits: an unfinished session leaves the trunk on the last
    // checkpoint it did commit, which is a shorter prefix of the same chain.
    ReleaseBranches();
}

void CtamChainRebuild::ReleaseBranches() noexcept
{
    for (uint64_t* key : {&m_pending_branch, &m_branch_key}) {
        if (*key == 0) continue;
        try { m_client.DeleteBranch(*key); } catch (...) {}
        *key = 0;
    }
    m_segment_len = 0;
}

std::optional<std::array<unsigned char, CtamRestClient::OUTPUT_SIZE>>
CtamChainRebuild::Advance(const Step& step, const std::string& parent_hash)
{
    if (m_finished) {
        throw std::runtime_error("CTAM chain rebuild cannot advance a finished session");
    }
    if (m_pending_branch != 0) {
        throw std::runtime_error("CTAM chain rebuild has an unresolved step: accept or discard it first");
    }
    if (parent_hash != m_tip_hash) {
        // Not an error: the file holds a block off the branch this session is
        // walking. The caller owns that fallback.
        return std::nullopt;
    }
    if (step.bng_height != m_tip_height + 1) {
        throw std::runtime_error(strprintf(
            "CTAM chain rebuild step for BNG height %u does not follow its tip at height %u",
            step.bng_height, m_tip_height));
    }

    // End the segment before hashing, never after: a resize is prepared against
    // the segment's parent checkpoint and must be consumed by the commit that
    // closes the segment it belongs to.
    const uint32_t step_context{step.difficulty.major_ctam_difficulty_context_size};
    if (m_segment_len > 0 && (step.starts_new_epoch || step_context != m_live_context_size)) {
        CommitSegment();
    }
    if (step_context != m_live_context_size) {
        const auto status{m_client.Status()};
        if (status.pending_context_resizes != 0) {
            throw std::runtime_error(
                "CTAM chain rebuild cannot stack a context resize onto an unattached transition");
        }
        m_live_context_size = m_client.AdminResizeContext(step_context).new_context_size;
    }

    const auto branch{m_client.PostCtaSha256Message(
        step.work_bytes, step.difficulty, /*keep_branch=*/true,
        m_branch_key == 0 ? std::nullopt : std::optional<uint64_t>{m_branch_key})};
    if (!branch.branch_kept || branch.branch_key == 0) {
        throw std::runtime_error(strprintf(
            "CTAM chain rebuild for BNG height %u did not retain a branch", step.bng_height));
    }
    m_pending_branch = branch.branch_key;
    m_pending_height = step.bng_height;
    return branch.digest;
}

void CtamChainRebuild::Accept(const std::string& block_hash)
{
    if (m_pending_branch == 0) {
        throw std::runtime_error("CTAM chain rebuild has no advanced step to accept");
    }
    // Only now is the parent branch unreachable: holding it until here is what
    // lets a rejected block leave the tip where it was.
    if (m_branch_key != 0) {
        try { m_client.DeleteBranch(m_branch_key); } catch (...) {}
    }
    m_branch_key = m_pending_branch;
    m_pending_branch = 0;
    m_tip_height = m_pending_height;
    m_tip_hash = block_hash;
    ++m_segment_len;
    ++m_advanced;
    if (m_segment_len >= CtamRestClient::MAX_REPLAY_SEGMENT_BLOCKS) {
        CommitSegment();
    }
}

void CtamChainRebuild::Discard() noexcept
{
    if (m_pending_branch == 0) return;
    try { m_client.DeleteBranch(m_pending_branch); } catch (...) {}
    m_pending_branch = 0;
}

void CtamChainRebuild::CommitSegment()
{
    if (m_segment_len == 0) return;
    const auto commit{m_client.CommitBranch(m_branch_key, m_tip_height, m_tip_hash)};
    if (commit.status != "committed") {
        throw std::runtime_error(strprintf(
            "CTAM chain rebuild commit for BNG height %u failed with status: %s",
            m_tip_height, commit.status));
    }
    // Any trunk change clears the daemon's branch registry wholesale, so the
    // branch this segment advanced is gone and the next one starts off the
    // trunk. Creating a branch is O(1), so that costs nothing.
    m_branch_key = 0;
    m_segment_len = 0;
    ++m_commits;

    const auto status{m_client.Status()};
    if (!status.bng_height || *status.bng_height != m_tip_height ||
        !status.bng_block_hash || *status.bng_block_hash != m_tip_hash ||
        status.context_size != m_live_context_size ||
        status.pending_context_resizes != 0) {
        throw std::runtime_error(strprintf(
            "CTAM chain rebuild commit for BNG height %u did not consume its context transition "
            "at the intended checkpoint", m_tip_height));
    }
    if (!status.state_in_sync) {
        throw std::runtime_error("CTAM chain rebuild committed live state but persistence is out of sync");
    }
}

CtamRestClient::StatusResult CtamChainRebuild::Finish()
{
    if (!m_finished) {
        Discard();
        try {
            CommitSegment();
        } catch (...) {
            ReleaseBranches();
            m_finished = true;
            throw;
        }
        m_finished = true;
    }
    return m_client.Status();
}

CtamRestClient::StatusResult CtamRestClient::EnsureReadyForMining(const CTAMDifficultyTriple& difficulty) const
{
    ValidateDifficultyTriple(difficulty);

    const StatusResult status = Status();
    if (status.status != "running") {
        throw std::runtime_error("CTAM status is not running");
    }
    if (status.context_size < difficulty.major_ctam_difficulty_context_size) {
        throw std::runtime_error("CTAM context_size is below the requested major difficulty");
    }
    if (difficulty.major_ctam_difficulty_context_size < CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE) {
        throw std::runtime_error("CTAM major difficulty is below the BNG consensus minimum");
    }
    return status;
}

CtamRestClient::MiningJob CtamRestClient::StartMiningJob(std::span<const unsigned char> work_bytes,
                                                         uint32_t nonce_offset,
                                                         uint32_t nonce_start,
                                                         uint32_t nonce_end,
                                                         const CTAMDifficultyTriple& difficulty,
                                                         std::span<const unsigned char> initial_state,
                                                         bool keep_branch) const
{
    ValidateDifficultyTriple(difficulty);
    ValidateMiningInputs(work_bytes, nonce_offset, nonce_start, nonce_end, initial_state);

    const UniValue payload = BuildMiningPayload(work_bytes, nonce_offset, nonce_start, nonce_end, difficulty, initial_state, keep_branch);
    const UniValue response = RequestJSON(EVHTTP_REQ_POST, "mining", payload.write());
    MiningJob job = ParseMiningJob(response, "/mining");

    if (job.nonce_start != nonce_start || job.nonce_end != nonce_end || job.nonce_offset != nonce_offset) {
        throw std::runtime_error("CTAM /mining returned nonce metadata that does not match the request");
    }
    if (job.energy_difficulty != difficulty.energy_difficulty ||
        job.major_ctam_difficulty_context_size != difficulty.major_ctam_difficulty_context_size ||
        job.minor_ctam_difficulty_rounds != difficulty.minor_ctam_difficulty_rounds) {
        throw std::runtime_error("CTAM /mining returned a difficulty tuple that does not match the request");
    }

    return job;
}

CtamRestClient::MiningJob CtamRestClient::GetMiningJob(std::string_view job_id) const
{
    if (job_id.empty()) {
        throw std::runtime_error("CTAM mining job id must not be empty");
    }

    const UniValue response = RequestJSON(EVHTTP_REQ_GET, "mining/" + std::string(job_id));
    MiningJob job = ParseMiningJob(response, "/mining/{job_id}");
    if (job.job_id != job_id) {
        throw std::runtime_error("CTAM /mining/{job_id} returned a different job_id");
    }
    return job;
}

CtamRestClient::MiningJob CtamRestClient::StopMiningJob(std::string_view job_id) const
{
    if (job_id.empty()) {
        throw std::runtime_error("CTAM mining job id must not be empty");
    }

    const UniValue response = RequestJSON(EVHTTP_REQ_POST, "mining/" + std::string(job_id) + "/stop", "{}");
    MiningJob job = ParseMiningJob(response, "/mining/{job_id}/stop");
    if (job.job_id != job_id) {
        throw std::runtime_error("CTAM /mining/{job_id}/stop returned a different job_id");
    }
    return job;
}

CtamRestClient::MineResult CtamRestClient::MineCSHA256(std::span<const unsigned char> work_bytes,
                                                       uint32_t nonce_offset,
                                                       uint32_t nonce_start,
                                                       uint32_t nonce_end,
                                                       const CTAMDifficultyTriple& difficulty,
                                                       std::span<const unsigned char> initial_state,
                                                       bool keep_branch) const
{
    ValidateDifficultyTriple(difficulty);
    ValidateMiningInputs(work_bytes, nonce_offset, nonce_start, nonce_end, initial_state);

    const UniValue payload = BuildMiningPayload(work_bytes, nonce_offset, nonce_start, nonce_end, difficulty, initial_state, keep_branch);
    const UniValue response = RequestJSON(EVHTTP_REQ_POST, "crypto/mine_csha256", payload.write());
    if (!response.exists("found") || !response["found"].isBool()) {
        throw std::runtime_error("CTAM /crypto/mine_csha256 did not return found");
    }
    if (!response.exists("branch_key") || !response["branch_key"].isNum()) {
        throw std::runtime_error("CTAM /crypto/mine_csha256 did not return branch_key");
    }
    if (!response.exists("branch_kept") || !response["branch_kept"].isBool()) {
        throw std::runtime_error("CTAM /crypto/mine_csha256 did not return branch_kept");
    }
    if (!response.exists("attempts") || !response["attempts"].isNum()) {
        throw std::runtime_error("CTAM /crypto/mine_csha256 did not return attempts");
    }

    MineResult result{
        .found = response["found"].get_bool(),
        .digest = std::nullopt,
        .branch_key = RequireJSONUInt64(response, "branch_key", "/crypto/mine_csha256"),
        .branch_kept = response["branch_kept"].get_bool(),
        .winning_nonce = std::nullopt,
        .nonce_start = nonce_start,
        .nonce_end = nonce_end,
        .nonce_offset = nonce_offset,
        .attempts = static_cast<uint64_t>(response["attempts"].getInt<int64_t>()),
        .energy_difficulty = difficulty.energy_difficulty,
        .major_ctam_difficulty_context_size = difficulty.major_ctam_difficulty_context_size,
        .minor_ctam_difficulty_rounds = difficulty.minor_ctam_difficulty_rounds,
    };

    if (response.exists("digest_hex") && !response["digest_hex"].isNull()) {
        if (!response["digest_hex"].isStr()) {
            throw std::runtime_error("CTAM /crypto/mine_csha256 returned a non-string digest_hex");
        }
        const auto digest = TryParseHex<unsigned char>(response["digest_hex"].get_str());
        if (!digest || digest->size() != OUTPUT_SIZE) {
            throw std::runtime_error("CTAM /crypto/mine_csha256 returned an invalid digest");
        }
        std::array<unsigned char, OUTPUT_SIZE> digest_array;
        std::copy(digest->begin(), digest->end(), digest_array.begin());
        result.digest = digest_array;
    }

    if (response.exists("winning_nonce") && !response["winning_nonce"].isNull()) {
        if (!response["winning_nonce"].isNum()) {
            throw std::runtime_error("CTAM /crypto/mine_csha256 returned a non-numeric winning_nonce");
        }
        const int64_t winning_nonce = response["winning_nonce"].getInt<int64_t>();
        if (winning_nonce < 0 || winning_nonce > std::numeric_limits<uint32_t>::max()) {
            throw std::runtime_error("CTAM /crypto/mine_csha256 returned an out-of-range winning_nonce");
        }
        result.winning_nonce = static_cast<uint32_t>(winning_nonce);
    }

    if (result.found && (!result.digest.has_value() || !result.winning_nonce.has_value())) {
        throw std::runtime_error("CTAM /crypto/mine_csha256 reported a solution without digest or winning_nonce");
    }
    if (!result.found && (result.digest.has_value() || result.winning_nonce.has_value())) {
        throw std::runtime_error("CTAM /crypto/mine_csha256 reported no solution but returned solution fields");
    }

    return result;
}
