// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_CRYPTO_CTAM_CLIENT_H
#define BITCOIN_CRYPTO_CTAM_CLIENT_H

#include <crypto/ctam_trunk_identity.h>
#include <span.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

class UniValue;

struct CTAMClientOptions {
    std::string base_url;
    int timeout_ms;
};

//! A failed call to the CTAM server: a transport failure (HttpStatus() == 0),
//! or a refusal carrying the error `code` a client dispatches on.
class CtamRestError : public std::runtime_error
{
public:
    CtamRestError(std::string message, int error);
    CtamRestError(std::string message, int http_status, std::string problem_code,
                  std::optional<std::string> block_hash = std::nullopt);

    int ErrorCode() const { return m_error; }
    int HttpStatus() const { return m_http_status; }
    const std::string& ProblemCode() const { return m_problem_code; }
    bool IsTimeout() const;
    bool IsProblem(std::string_view code) const { return m_problem_code == code; }
    //! The block an `already-connected` refusal names.
    const std::optional<std::string>& BlockHash() const { return m_block_hash; }

private:
    int m_error{-1};
    int m_http_status{0};
    std::string m_problem_code;
    std::optional<std::string> m_block_hash;
};

//! The client of the CTAM server 1.0: seven routes, none of which moves state
//! other than connecting a block. Block hashes are strings as
//! uint256::ToString() writes them; headers are the 119 serialized bytes.
class CtamRestClient
{
public:
    static constexpr std::size_t OUTPUT_SIZE{32};
    using Digest = std::array<unsigned char, OUTPUT_SIZE>;

    struct InfoResult {
        std::string ctam_version;
        //! S0, the network identity. Compare against ComputeCtamS0() from chain
        //! parameters; never adopt it.
        CtamTrunkHash network_s0_hash;
        std::string seed_blob_sha256;
        uint32_t initial_context_size;
        std::string genesis;
        uint64_t epoch_blocks;
        uint64_t big_period_blocks;
        uint64_t blocks;
        uint64_t branches;
    };

    struct Tip {
        std::string hash;
        uint64_t height;
    };

    struct BlocksResult {
        uint64_t blocks;
        uint64_t branches;
        std::vector<Tip> tips;
    };

    struct ContextResult {
        std::string hash;
        uint64_t height;
        uint64_t e;
        uint64_t k;
        uint64_t l;
    };

    struct ConnectResult {
        std::string hash;
        uint64_t height;
        Digest digest;
    };

    struct MineResult {
        bool found;
        uint32_t nonce;
        std::vector<unsigned char> header;
        Digest digest;
    };

    explicit CtamRestClient(const CTAMClientOptions& options);
    ~CtamRestClient();

    UniValue Health() const;
    InfoResult Info() const;
    BlocksResult Blocks() const;
    //! GET /blocks/{hash}/context, or nullopt when the block is not connected.
    std::optional<ContextResult> Context(std::string_view block_hash) const;
    //! POST /blocks/connect. A refusal throws CtamRestError with its code.
    ConnectResult Connect(std::span<const unsigned char> header) const;
    //! POST /mine over nonces [nonce_start, nonce_end]. Stores nothing.
    MineResult Mine(std::span<const unsigned char> header, uint32_t nonce_start, uint32_t nonce_end) const;
    //! POST /admin/reset: the server forgets every block not on its disk.
    void AdminReset() const;

private:
    //! Reusable libevent transport state (event base + persistent HTTP/1.1
    //! connection). Created lazily, discarded whenever connection reuse would
    //! be unsafe, and recreated on the next request.
    struct Transport;

    UniValue RequestJSON(int method, std::string_view path, std::string_view body = {}) const;
    //! Perform one request attempt on the persistent transport. Requires
    //! m_transport_mutex to be held by the caller.
    UniValue RequestOnce(int method, const std::string& target, std::string_view body) const;
    Transport& EnsureTransport() const;
    void ResetTransport() const;

    std::string m_host;
    uint16_t m_port;
    std::string m_target_prefix;
    int m_timeout_ms;
    //! Serializes requests: one HTTP/1.1 connection must not carry
    //! interleaved requests from concurrent callers.
    mutable std::mutex m_transport_mutex;
    mutable std::unique_ptr<Transport> m_transport;
};

//! Return the process-local client for one CTAM endpoint. A BNG process has
//! one CTAM server per node, and all validation, mining, and synchronization
//! paths for that endpoint share its persistent transport and request ordering.
std::shared_ptr<CtamRestClient> GetSharedCtamRestClient(const CTAMClientOptions& options);

#endif // BITCOIN_CRYPTO_CTAM_CLIENT_H
