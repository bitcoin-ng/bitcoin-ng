// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_NODE_CTAM_MINER_H
#define BITCOIN_NODE_CTAM_MINER_H

#include <crypto/ctam_client.h>
#include <pow.h>
#include <uint256.h>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

class ArgsManager;
class CBlockHeader;
class CBlockIndex;
class ChainstateManager;

namespace Consensus {
struct Params;
}

namespace util {
class SignalInterrupt;
} // namespace util

namespace node {

struct CtamMiningOptions {
    CTAMClientOptions client_options;
};

enum class CtamVerificationStatus {
    VALID,
    INVALID_HEADER,
    //! The CTAM server and the node disagree about the parent: cannot tell.
    BRANCH_STATE_MISMATCH,
    BACKEND_UNAVAILABLE,
};

struct CtamPowHashResult {
    CtamVerificationStatus status;
    //! Defined when CTAM computed a digest (VALID or INVALID_HEADER).
    uint256 pow_hash;
    std::string problem_code;
    std::string detail;

    explicit operator bool() const { return status == CtamVerificationStatus::VALID; }
};

CtamMiningOptions GetCtamMiningOptions(const ArgsManager& args);

//! The energy-difficulty acceptance rule, and the counterpart of the CTAM
//! server's nonce-search stop condition.
//!
//! A CTA-SHA256 digest is a **little-endian** 256-bit integer — byte 0 least
//! significant — exactly how Bitcoin Core reads a block hash through
//! `UintToArith256`. The CTAM server reads it the same way. Changing this
//! changes the set of accepted digests, so it must stay in lockstep with the
//! CTAM server.
//!
//! This is the **energy** dimension only. The memory dimension
//! (`nMajorWorkCtxSize`) is not a target comparison at all: it is an equality
//! check against the epoch's scheduled context size, bound by
//! `CheckHeaderProofOfWork`. It is *priced* separately, in `GetBlockProof`.
//!
//! Throws if `bits` does not encode a usable target. Unreachable while
//! ContextualCheckBlockHeader binds nBits to the expected schedule first.
bool DigestMeetsTarget(const std::array<unsigned char, CtamRestClient::OUTPUT_SIZE>& digest, unsigned int bits);

//! The node's one path to its CTAM server: a header is verified by connecting
//! it, and mined by searching nonce ranges and then connecting the winner.
class CtamMiningBackend
{
public:
    explicit CtamMiningBackend(const ArgsManager& args);

    //! Search nonces from header.nNonce, at most `max_tries` of them, one
    //! POST /mine range at a time, and connect the header that meets its nBits.
    //! Stops between ranges when `interrupt` fires or `still_current` says the
    //! header's parent is no longer worth extending. On success sets
    //! header.nNonce and *pow_hash. `max_tries` is decremented by the nonces
    //! searched.
    bool SolveHeader(const util::SignalInterrupt& interrupt, CBlockHeader& header, uint64_t& max_tries,
                     uint256* pow_hash = nullptr, const std::function<bool()>& still_current = {}) const;
    //! SolveHeader on the active tip: refuses a header that does not extend it,
    //! and stops when the tip moves. If the server does not hold the tip, its
    //! lineage is connected from the index first (RepairCtamLineage), which
    //! throws CtamRepairLimitError past the repair limit.
    bool SolveHeader(ChainstateManager& chainman, CBlockHeader& header, uint64_t& max_tries, uint256* pow_hash = nullptr) const;

    //! Verify a header by connecting it on the CTAM server, against the
    //! **trusted** work requirement for its period. The server hashes the
    //! header against its parent and reads the difficulty from the header;
    //! validation has already bound those fields to `expected`, and the
    //! returned digest is checked against `expected.nBits` again here, so a
    //! peer never proves its work against a target it chose.
    //!
    //! When the server lacks the parent, the lineage from the highest ancestor
    //! it has is connected first, from the block index, and the header is
    //! connected again.
    CtamPowHashResult GetPowHash(const CBlockHeader& header, const WorkRequirements& expected,
                                 const CBlockIndex* parent, const Consensus::Params& params) const;

    const std::shared_ptr<CtamRestClient>& SharedClient() const { return m_client; }
    const std::string& Endpoint() const { return m_endpoint; }

private:
    CtamMiningOptions m_options;
    std::shared_ptr<CtamRestClient> m_client;
    std::string m_endpoint;
};

} // namespace node

#endif // BITCOIN_NODE_CTAM_MINER_H
