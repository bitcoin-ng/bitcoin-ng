// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <node/ctam_miner.h>

#include <arith_uint256.h>
#include <chain.h>
#include <common/args.h>
#include <crypto/ctam_mining.h>
#include <crypto/ctam_trunk_identity.h>
#include <logging.h>
#include <node/ctam_sync.h>
#include <primitives/block.h>
#include <sync.h>
#include <tinyformat.h>
#include <util/signalinterrupt.h>
#include <validation.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

//! The floor reached from the consensus side and the floor that goes into S0
//! are the same number. They are declared apart because they are different
//! concepts -- one bounds a retarget, the other pins a preimage -- so bind them
//! here rather than leaving a silent coincidence: a drift must be a compile
//! error, not a handshake that fails against every correctly configured server.
static_assert(BNG_MAJOR_WORK_CTX_SIZE_DEFAULT == CTAM_S0_FLOOR_CONTEXT_SIZE,
              "the S0 preimage must be pinned at the protocol floor context size");

namespace node {
namespace {

constexpr int DEFAULT_CTAM_TIMEOUT_MS{5000};
//! The first POST /mine range. Ranges grow while a range takes under a quarter
//! of the request timeout, so a slow server is never asked for more than it
//! can search before the client gives up on the reply.
constexpr uint64_t CTAM_FIRST_MINE_RANGE{16};

//! The detail of an invalid proof of work, whether the node found the digest
//! short of its expected nBits or the server refused the header with bad-pow.
constexpr std::string_view POW_MISS_DETAIL{"CTA-SHA256 digest does not meet the expected work requirement"};

CtamVerificationStatus StatusOf(const CtamRestError& error)
{
    if (error.HttpStatus() == 0 || error.HttpStatus() >= 500) return CtamVerificationStatus::BACKEND_UNAVAILABLE;
    if (error.IsProblem("bad-pow")) return CtamVerificationStatus::INVALID_HEADER;
    return CtamVerificationStatus::BRANCH_STATE_MISMATCH;
}

//! Connect one header; a header the server already holds answers with the hash
//! it was connected under.
uint256 ConnectHeader(CtamRestClient& client, const CBlockHeader& header)
{
    try {
        return uint256{client.Connect(SerializeCtamHeader(header)).digest};
    } catch (const CtamRestError& e) {
        if (!e.IsProblem("already-connected") || !e.BlockHash()) throw;
        const auto hash{uint256::FromHex(*e.BlockHash())};
        if (!hash) throw std::runtime_error("CTAM already-connected refusal names a malformed hash");
        return *hash;
    }
}

} // namespace

bool DigestMeetsTarget(const std::array<unsigned char, CtamRestClient::OUTPUT_SIZE>& digest, unsigned int bits)
{
    arith_uint256 target;
    bool negative{false};
    bool overflow{false};
    target.SetCompact(bits, &negative, &overflow);
    if (negative || overflow || target == 0) {
        // Unreachable while ContextualCheckBlockHeader binds nBits to the
        // expected schedule before any CTAM call: a malformed target here means
        // BNG's own difficulty state is wrong, not that a peer misbehaved.
        throw std::runtime_error("CTAM energy difficulty encodes an invalid target");
    }
    return UintToArith256(uint256{digest}) <= target;
}

CtamMiningOptions GetCtamMiningOptions(const ArgsManager& args)
{
    return {
        .client_options = {
            .base_url = args.GetArg("-ctamresturl", "http://127.0.0.1:8080/"),
            .timeout_ms = static_cast<int>(args.GetIntArg("-ctamtimeoutms", DEFAULT_CTAM_TIMEOUT_MS)),
        },
    };
}

CtamMiningBackend::CtamMiningBackend(const ArgsManager& args)
    : m_options{GetCtamMiningOptions(args)},
      m_client{GetSharedCtamRestClient(m_options.client_options)},
      m_endpoint{m_options.client_options.base_url}
{
}

bool CtamMiningBackend::SolveHeader(const util::SignalInterrupt& interrupt, CBlockHeader& header, uint64_t& max_tries,
                                    uint256* pow_hash, const std::function<bool()>& still_current) const
{
    CtamRestClient& client{*m_client};
    const auto quarter_timeout{std::chrono::milliseconds{m_options.client_options.timeout_ms / 4}};
    uint64_t range{CTAM_FIRST_MINE_RANGE};
    while (max_tries > 0 && !interrupt && (!still_current || still_current())) {
        const uint32_t nonce_start{header.nNonce};
        const uint64_t span{std::min({range, max_tries, uint64_t{std::numeric_limits<uint32_t>::max()} - nonce_start + 1})};
        const uint32_t nonce_end{static_cast<uint32_t>(nonce_start + span - 1)};

        const auto started{std::chrono::steady_clock::now()};
        // The server runs one search at a time. A second client's search
        // makes this one give up: the header is neither valid nor invalid.
        const auto mined{[&] {
            try {
                return client.Mine(SerializeCtamHeader(header), nonce_start, nonce_end);
            } catch (const CtamRestError& e) {
                if (!e.IsProblem("already-mining")) throw;
                throw std::runtime_error(strprintf("CTAM server at %s is running another search (already-mining); "
                                                   "giving up this one", m_endpoint));
            }
        }()};
        if (std::chrono::steady_clock::now() - started < quarter_timeout) range *= 2;

        if (mined.found) {
            if (mined.nonce < nonce_start || mined.nonce > nonce_end) {
                throw std::runtime_error("CTAM /mine returned a nonce outside the requested range");
            }
            max_tries -= mined.nonce - nonce_start + 1;
            header.nNonce = mined.nonce;
            const uint256 hash{ConnectHeader(client, header)};
            if (hash != uint256{mined.digest}) {
                throw std::runtime_error(strprintf("CTAM connected the mined header as %s, but /mine found %s",
                                                   hash.ToString(), uint256{mined.digest}.ToString()));
            }
            if (pow_hash) *pow_hash = hash;
            return true;
        }
        max_tries -= span;
        if (nonce_end == std::numeric_limits<uint32_t>::max()) return false;
        header.nNonce = nonce_end + 1;
    }
    return false;
}

bool CtamMiningBackend::SolveHeader(ChainstateManager& chainman, CBlockHeader& header, uint64_t& max_tries, uint256* pow_hash) const
{
    const auto extends_tip{[&] {
        LOCK(::cs_main);
        const CBlockIndex* tip{chainman.ActiveChain().Tip()};
        return tip != nullptr && tip->GetBlockHash() == header.hashPrevBlock;
    }};
    if (!extends_tip()) return false;
    try {
        return SolveHeader(chainman.m_interrupt, header, max_tries, pow_hash, extends_tip);
    } catch (const CtamRestError& e) {
        if (!e.IsProblem("parent-not-connected")) throw;
    }
    // The server does not hold the block this header extends: connect that
    // block's lineage from the index, up to the repair limit, and search again.
    const CBlockIndex* parent{WITH_LOCK(::cs_main, return chainman.m_blockman.LookupBlockIndex(header.hashPrevBlock))};
    if (parent == nullptr) return false;
    RepairCtamLineage(*m_client, parent, chainman.GetConsensus());
    return SolveHeader(chainman.m_interrupt, header, max_tries, pow_hash, extends_tip);
}

CtamPowHashResult CtamMiningBackend::GetPowHash(const CBlockHeader& header, const WorkRequirements& expected,
                                                const CBlockIndex* parent, const Consensus::Params& params) const
{
    CtamRestClient& client{*m_client};
    try {
        uint256 hash;
        try {
            hash = ConnectHeader(client, header);
        } catch (const CtamRestError& e) {
            if (!e.IsProblem("parent-not-connected") || parent == nullptr) throw;
            // The server does not hold the parent's lineage: connect it from
            // the index, up to the repair limit, and ask again.
            RepairCtamLineage(client, parent, params);
            hash = ConnectHeader(client, header);
        }
        std::array<unsigned char, CtamRestClient::OUTPUT_SIZE> digest;
        std::copy(hash.begin(), hash.end(), digest.begin());
        if (!DigestMeetsTarget(digest, expected.nBits)) {
            return {
                .status = CtamVerificationStatus::INVALID_HEADER,
                .pow_hash = hash,
                .problem_code = {},
                .detail = std::string{POW_MISS_DETAIL},
            };
        }
        return {.status = CtamVerificationStatus::VALID, .pow_hash = hash, .problem_code = {}, .detail = {}};
    } catch (const CtamRestError& e) {
        const CtamVerificationStatus status{StatusOf(e)};
        return {.status = status, .pow_hash = {}, .problem_code = e.ProblemCode(),
                .detail = status == CtamVerificationStatus::INVALID_HEADER ? std::string{POW_MISS_DETAIL} : std::string{e.what()}};
    } catch (const std::exception& e) {
        return {.status = CtamVerificationStatus::BACKEND_UNAVAILABLE, .pow_hash = {}, .problem_code = {}, .detail = e.what()};
    }
}

} // namespace node
