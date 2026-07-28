// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_NODE_CTAM_MINER_H
#define BITCOIN_NODE_CTAM_MINER_H

#include <crypto/ctam_client.h>
#include <crypto/ctam_mining.h>
#include <sync.h>
#include <uint256.h>

#include <cstdint>
#include <string>

class ArgsManager;
class CBlockHeader;
class CBlockIndex;
class ChainstateManager;

namespace util {
class SignalInterrupt;
} // namespace util

namespace node {

struct CtamMiningOptions {
    CTAMClientOptions client_options;
};

struct CtamNonceRange {
    uint32_t start{0};
    uint32_t end{0};
};

struct CtamSolvedHeader {
    uint32_t nonce{0};
    uint256 digest;
};

enum class CtamVerificationStatus {
    VALID,
    INVALID_HEADER,
    BRANCH_STATE_MISMATCH,
    TRUNK_MOVED,
    BACKEND_UNAVAILABLE,
};

struct CtamVerificationResult {
    CtamVerificationStatus status;
    std::string problem_code;
    std::string detail;

    explicit operator bool() const { return status == CtamVerificationStatus::VALID; }
};

CtamMiningOptions GetCtamMiningOptions(const ArgsManager& args);
CTAMDifficultyTriple BuildCtamDifficulty(const CBlockHeader& header);

//! Mining lifecycle bridge used by the synchronous ActiveTipChange signal
//! and the asynchronous CTAM trunk applier. A tip change only signals here;
//! the mining thread cooperatively stops its concrete job, and the applier
//! waits until that stop has reached a terminal daemon state before resize,
//! rewind, or commit.
void NotifyCtamTipChanged();
bool WaitForCtamMiningCancellation();
void InvalidateCtamVerificationBranches(std::string_view endpoint);

//! Serializes every read-status-then-mutate-trunk sequence across the
//! process: CtamMiningBackend::SolveHeader's precondition check and winner
//! commit, and node::CtamNodeSync's reconcile/commit/rewind (node/ctam_sync.h).
//! Those paths share one endpoint-scoped CtamRestClient, while this mutex
//! protects the larger multi-request transaction so a mining commit and a
//! concurrent tip-movement commit cannot interleave against the daemon. See
//! "Node-scoped single client + mutex" in
//! doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/reorg-n-ctam-orchestration.md.
//!
//! Lock-ordering invariant: validation may hold cs_main and then the
//! verification-generation mutex, but never takes this trunk mutex.
//! Reconciliation may take this mutex and briefly inspect immutable block
//! index ancestry under cs_main. The paths therefore never form a
//! cs_main -> trunk-mutex edge. Branch verification detects a concurrent
//! generation change through paired CTAM tip preconditions and rebuilds once
//! from a fresh status instead of permanently rejecting the header.
Mutex& GetCtamTrunkMutex();

//! Serializes branch-based header verification against ordinary async
//! connect commits. A commit first crosses cs_main and then takes this mutex;
//! ProcessNewBlockHeaders holds cs_main across its batch, so a commit cannot
//! clear CTAM's branch registry between two headers in one ordered run.
Mutex& GetCtamVerificationGenerationMutex();

//! True iff `status` already reflects the trunk committed exactly at
//! (height, hash) under the given context size. Shared by VerifyHeader's
//! already-committed shortcut and node::CtamNodeSync's idempotent
//! commit/rewind checks.
bool CtamTrunkMatchesBlock(const CtamRestClient::StatusResult& status, int height, const uint256& hash, uint32_t expected_context_size);

class CtamMiningBackend
{
public:
    explicit CtamMiningBackend(const ArgsManager& args);

    uint32_t GetLiveContextSize() const;
    CTAMDifficultyTriple BuildDifficulty(const CBlockHeader& header) const;
    CtamHeaderMiningWork BuildHeaderWork(const CBlockHeader& header) const;

    bool SolveHeader(const util::SignalInterrupt& interrupt, CBlockHeader& header, uint64_t& max_tries, int expected_trunk_height, const uint256& expected_trunk_hash) const;
    bool SolveHeader(ChainstateManager& chainman, CBlockHeader& header, uint64_t& max_tries) const;
    CtamVerificationResult VerifyHeader(const CBlockHeader& header, int expected_parent_height, const uint256& expected_parent_hash,
                                        uint32_t expected_parent_context_size = 0,
                                        const CBlockIndex* expected_parent_index = nullptr,
                                        const CBlockIndex* active_tip_index = nullptr) const;

    const std::shared_ptr<CtamRestClient>& SharedClient() const { return m_client; }
    const std::string& Endpoint() const { return m_endpoint; }

private:
    CtamVerificationResult VerifyHeaderOnce(const CBlockHeader& header, int expected_parent_height,
                                            const uint256& expected_parent_hash,
                                            uint32_t expected_parent_context_size,
                                            const CBlockIndex* expected_parent_index,
                                            const CBlockIndex* active_tip_index) const;

    CtamMiningOptions m_options;
    std::shared_ptr<CtamRestClient> m_client;
    std::string m_endpoint;
};

} // namespace node

#endif // BITCOIN_NODE_CTAM_MINER_H
