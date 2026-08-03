// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_NODE_CTAM_MINER_H
#define BITCOIN_NODE_CTAM_MINER_H

#include <crypto/ctam_client.h>
#include <crypto/ctam_mining.h>
#include <pow.h>
#include <sync.h>
#include <uint256.h>

#include <array>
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

struct CtamPowHashResult {
    CtamVerificationStatus status;
    //! Defined when CTAM computed a digest (VALID or INVALID_HEADER).
    uint256 pow_hash;
    std::string problem_code;
    std::string detail;

    explicit operator bool() const { return status == CtamVerificationStatus::VALID; }
};

struct CtamParentAnchor {
    int height;
    uint256 hash;
    uint32_t context_size;
    const CBlockIndex* index{nullptr};
    const CBlockIndex* active_tip{nullptr};
};

CtamMiningOptions GetCtamMiningOptions(const ArgsManager& args);

//! Build the CTAM difficulty tuple from a header's own fields.
//!
//! Only sound where the header is already trusted: a block template this node
//! built, or a header already accepted into the block index. Header
//! *verification* must use the WorkRequirements overload instead — a header off
//! the wire is a claim, not an authority.
CTAMDifficultyTriple BuildCtamDifficulty(const CBlockHeader& header);

//! Build the CTAM difficulty tuple from the trusted period requirement.
CTAMDifficultyTriple BuildCtamDifficulty(const WorkRequirements& expected);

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

//! The energy-difficulty acceptance rule, and the counterpart of the daemon's
//! nonce-search stop condition.
//!
//! A CTA-SHA256 digest is a **little-endian** 256-bit integer — byte 0 least
//! significant — exactly how Bitcoin Core reads a block hash through
//! `UintToArith256`. Before CTAM 0.5.1 this compared a big-endian byte array
//! against a big-endian target, and the daemon's `hash_meets_target` carried the
//! identical bug, so the two agreed with each other and nothing looked broken.
//! Both were fixed together. Changing this changes the set of accepted digests,
//! so it must stay in lockstep with the daemon.
//!
//! This is the **energy** dimension only. The memory dimension
//! (`nMajorWorkCtxSize`) is not a target comparison at all: it is an equality
//! check against the epoch's scheduled context size, bound by
//! `CheckHeaderProofOfWork`. It is *priced* separately, in `GetBlockProof`,
//! which multiplies these attempts by the per-attempt memory cost so chainwork
//! measures total cost rather than attempts alone.
//!
//! Throws if `bits` does not encode a usable target. Unreachable while
//! ContextualCheckBlockHeader binds nBits to the expected schedule first.
bool DigestMeetsTarget(const std::array<unsigned char, CtamRestClient::OUTPUT_SIZE>& digest, unsigned int bits);

class CtamMiningBackend
{
public:
    explicit CtamMiningBackend(const ArgsManager& args);

    uint32_t GetLiveContextSize() const;
    CTAMDifficultyTriple BuildDifficulty(const CBlockHeader& header) const;
    CtamHeaderMiningWork BuildHeaderWork(const CBlockHeader& header) const;

    //! Derive genesis from CTAM's zero state for the startup daemon/chain
    //! consistency check. If the daemon already has a committed trunk, its
    //! state is saved and restored around the zero-state calculation.
    uint256 GetGenesisPowHash(const CBlockHeader& genesis) const;

    bool SolveHeader(const util::SignalInterrupt& interrupt, CBlockHeader& header, uint64_t& max_tries, int expected_trunk_height, const uint256& expected_trunk_hash, uint256* pow_hash = nullptr) const;
    bool SolveHeader(ChainstateManager& chainman, CBlockHeader& header, uint64_t& max_tries, uint256* pow_hash = nullptr) const;
    //! Verify a candidate header's CTAM proof against the **trusted** work
    //! requirement for its period.
    //!
    //! `expected` drives the CTAM call and the target comparison. The header's
    //! own nBits/nMajorWorkCtxSize/nMinorWorkRounds are never used here: they are
    //! peer-supplied claims, and letting them pick their own difficulty would
    //! make the proof self-referential.
    CtamPowHashResult GetPowHash(const CBlockHeader& header, const WorkRequirements& expected,
                                const CtamParentAnchor& parent,
                                const Consensus::Params& params) const;

    const std::shared_ptr<CtamRestClient>& SharedClient() const { return m_client; }
    const std::string& Endpoint() const { return m_endpoint; }

private:
    CtamPowHashResult GetPowHashOnce(const CBlockHeader& header, const WorkRequirements& expected,
                                            const Consensus::Params& params,
                                            int expected_parent_height,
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
