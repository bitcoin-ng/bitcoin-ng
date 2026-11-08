// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <crypto/ctam_client.h>

#include <logging.h>
#include <support/events.h>
#include <uint256.h>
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

std::string RequireJSONString(const UniValue& response, std::string_view field, std::string_view endpoint)
{
    const std::string field_name{field};
    if (!response.exists(field_name) || !response[field_name].isStr()) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " did not return string " + field_name);
    }
    return response[field_name].get_str();
}

bool RequireJSONBool(const UniValue& response, std::string_view field, std::string_view endpoint)
{
    const std::string field_name{field};
    if (!response.exists(field_name) || !response[field_name].isBool()) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " did not return boolean " + field_name);
    }
    return response[field_name].get_bool();
}

//! Parse a CTAM trunk identity: 64 hex characters, either case on the wire.
//!
//! A missing or non-string field means the server is not a CTAM server 1.0,
//! and the error says so: "wrong CTAM" is the first thing to check when a node
//! will not start.
CtamTrunkHash RequireJSONTrunkHash(const UniValue& response, std::string_view field, std::string_view endpoint)
{
    const std::string field_name{field};
    if (!response.exists(field_name) || !response[field_name].isStr()) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " did not return string " + field_name +
                                 "; this requires a CTAM server 1.0");
    }
    const auto parsed{CtamTrunkHashFromHex(response[field_name].get_str())};
    if (!parsed) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " returned " + field_name +
                                 " that is not 64 hex characters");
    }
    return *parsed;
}


std::vector<unsigned char> RequireJSONHex(const UniValue& response, std::string_view field, std::size_t size, std::string_view endpoint)
{
    const std::string hex{RequireJSONString(response, field, endpoint)};
    const auto bytes{TryParseHex<unsigned char>(hex)};
    if (!bytes || bytes->size() != size) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " returned " + std::string(field) +
                                 " that is not " + std::to_string(size) + " bytes of hex");
    }
    return *bytes;
}

//! `digest` is written as uint256::ToString() writes it, like every block hash
//! the API returns; the bytes are the digest's own order.
CtamRestClient::Digest RequireJSONDigest(const UniValue& response, std::string_view endpoint)
{
    const auto value{uint256::FromHex(RequireJSONString(response, "digest", endpoint))};
    if (!value) {
        throw std::runtime_error("CTAM " + std::string(endpoint) + " returned digest that is not 64 hex characters");
    }
    CtamRestClient::Digest digest;
    std::copy(value->begin(), value->end(), digest.begin());
    return digest;
}

UniValue HeaderPayload(std::span<const unsigned char> header)
{
    UniValue payload(UniValue::VOBJ);
    payload.pushKV("header_hex", HexStr(header));
    return payload;
}

} // namespace

CtamRestError::CtamRestError(std::string message, int error)
    : std::runtime_error{std::move(message)}, m_error{error}
{
}

CtamRestError::CtamRestError(std::string message, int http_status, std::string problem_code,
                             std::optional<std::string> block_hash)
    : std::runtime_error{std::move(message)}, m_http_status{http_status}, m_problem_code{std::move(problem_code)},
      m_block_hash{std::move(block_hash)}
{
}

bool CtamRestError::IsTimeout() const
{
    return m_error == EVREQ_HTTP_TIMEOUT;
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
    if (response.status < 200 || response.status >= 300) {
        std::string code;
        std::string detail;
        std::optional<std::string> block_hash;
        try {
            const UniValue problem{ParseJSONObject(response.body)};
            if (problem.exists("code") && problem["code"].isStr()) code = problem["code"].get_str();
            if (problem.exists("error") && problem["error"].isStr()) detail = problem["error"].get_str();
            if (problem.exists("hash") && problem["hash"].isStr()) block_hash = problem["hash"].get_str();
        } catch (...) {
            // A 501 is answered with an HTML page, not JSON.
        }
        std::string message{"CTAM REST endpoint returned HTTP " + std::to_string(response.status)};
        if (!code.empty()) message += " (" + code + ")";
        if (!detail.empty()) message += ": " + detail;
        throw CtamRestError{std::move(message), response.status, std::move(code), std::move(block_hash)};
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
        // The server may close an idle keep-alive connection at any time, a
        // restarted server always has; a request written to such a connection
        // fails without ever reaching CTAM. Reconnect and retry exactly once.
        // Every route is safe to repeat: GETs and POST /mine store nothing,
        // and a repeated POST /blocks/connect is refused as already-connected
        // with the block's hash. A timeout means the request may still be in
        // flight server-side, and an HTTP answer is an answer.
        if (!reused_connection || e.IsTimeout() || e.HttpStatus() != 0) {
            throw;
        }
        LogDebug(BCLog::CTAM, "CTAM REST %s failed on a reused connection (%s); reconnecting for one retry\n", target, e.what());
        return RequestOnce(method, target, body);
    }
}

UniValue CtamRestClient::Health() const
{
    return RequestJSON(EVHTTP_REQ_GET, "health");
}

CtamRestClient::InfoResult CtamRestClient::Info() const
{
    constexpr std::string_view endpoint{"/info"};
    const UniValue response{RequestJSON(EVHTTP_REQ_GET, "info")};
    return InfoResult{
        .ctam_version = RequireJSONString(response, "ctam_version", endpoint),
        .network_s0_hash = RequireJSONTrunkHash(response, "network_s0_hash", endpoint),
        .seed_blob_sha256 = RequireJSONString(response, "seed_blob_sha256", endpoint),
        .initial_context_size = RequireJSONUInt32(response, "initial_context_size", endpoint),
        .genesis = RequireJSONString(response, "genesis", endpoint),
        .epoch_blocks = RequireJSONUInt64(response, "epoch_blocks", endpoint),
        .big_period_blocks = RequireJSONUInt64(response, "big_period_blocks", endpoint),
        .blocks = RequireJSONUInt64(response, "blocks", endpoint),
        .branches = RequireJSONUInt64(response, "branches", endpoint),
    };
}

CtamRestClient::BlocksResult CtamRestClient::Blocks() const
{
    constexpr std::string_view endpoint{"/blocks"};
    const UniValue response{RequestJSON(EVHTTP_REQ_GET, "blocks")};
    BlocksResult result{
        .blocks = RequireJSONUInt64(response, "blocks", endpoint),
        .branches = RequireJSONUInt64(response, "branches", endpoint),
        .tips = {},
    };
    if (!response.exists("tips") || !response["tips"].isArray()) {
        throw std::runtime_error("CTAM /blocks did not return an array tips");
    }
    for (const UniValue& tip : response["tips"].getValues()) {
        result.tips.push_back(Tip{
            .hash = RequireJSONString(tip, "hash", endpoint),
            .height = RequireJSONUInt64(tip, "nHeight", endpoint),
        });
    }
    return result;
}

std::optional<CtamRestClient::ContextResult> CtamRestClient::Context(std::string_view block_hash) const
{
    constexpr std::string_view endpoint{"/blocks/{hash}/context"};
    UniValue response;
    try {
        response = RequestJSON(EVHTTP_REQ_GET, "blocks/" + std::string(block_hash) + "/context");
    } catch (const CtamRestError& e) {
        if (e.IsProblem("not-found")) return std::nullopt;
        throw;
    }
    if (!response.exists("composite_index") || !response["composite_index"].isObject()) {
        throw std::runtime_error("CTAM /blocks/{hash}/context did not return a composite_index");
    }
    const UniValue& composite_index{response["composite_index"]};
    return ContextResult{
        .hash = RequireJSONString(response, "hash", endpoint),
        .height = RequireJSONUInt64(response, "nHeight", endpoint),
        .e = RequireJSONUInt64(composite_index, "e", endpoint),
        .k = RequireJSONUInt64(composite_index, "k", endpoint),
        .l = RequireJSONUInt64(composite_index, "l", endpoint),
    };
}

CtamRestClient::ConnectResult CtamRestClient::Connect(std::span<const unsigned char> header) const
{
    constexpr std::string_view endpoint{"/blocks/connect"};
    const UniValue response{RequestJSON(EVHTTP_REQ_POST, "blocks/connect", HeaderPayload(header).write())};
    return ConnectResult{
        .hash = RequireJSONString(response, "hash", endpoint),
        .height = RequireJSONUInt64(response, "nHeight", endpoint),
        .digest = RequireJSONDigest(response, endpoint),
    };
}

CtamRestClient::MineResult CtamRestClient::Mine(std::span<const unsigned char> header, uint32_t nonce_start, uint32_t nonce_end) const
{
    constexpr std::string_view endpoint{"/mine"};
    if (nonce_end < nonce_start) {
        throw std::runtime_error("CTAM mining nonce_end must be greater than or equal to nonce_start");
    }
    UniValue payload{HeaderPayload(header)};
    payload.pushKV("nonce_start", nonce_start);
    payload.pushKV("nonce_end", nonce_end);
    const UniValue response{RequestJSON(EVHTTP_REQ_POST, "mine", payload.write())};
    if (!RequireJSONBool(response, "found", endpoint)) {
        return MineResult{.found = false, .nonce = 0, .header = {}, .digest = {}};
    }
    return MineResult{
        .found = true,
        .nonce = RequireJSONUInt32(response, "nonce", endpoint),
        .header = RequireJSONHex(response, "header_hex", header.size(), endpoint),
        .digest = RequireJSONDigest(response, endpoint),
    };
}

void CtamRestClient::AdminReset() const
{
    RequestJSON(EVHTTP_REQ_POST, "admin/reset", "{}");
}
