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

class ArgsManager;
class CBlockHeader;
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

CtamMiningOptions GetCtamMiningOptions(const ArgsManager& args);
CTAMDifficultyTriple BuildCtamDifficulty(const CBlockHeader& header);

//! Serializes every read-status-then-mutate-trunk sequence across the
//! process: CtamMiningBackend::SolveHeader's precondition check and winner
//! commit, and node::CtamNodeSync's reconcile/commit/rewind (node/ctam_sync.h).
//! Each of those constructs its own CtamRestClient, so this mutex -- not
//! per-instance state -- is what prevents two independent trunk-mutating
//! sequences (e.g. a mining commit and a concurrent tip-movement commit)
//! from interleaving against the daemon. See "Node-scoped single client +
//! mutex" in
//! doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/reorg-n-ctam-orchestration.md.
//!
//! Lock-ordering invariant: this mutex and cs_main are never nested in the
//! same thread in the cs_main-then-trunk-mutex direction. node::
//! EnsureCtamAlignedTo (the only caller that touches cs_main while holding
//! this mutex) relies on that: it briefly takes-and-releases cs_main for
//! block-index reads while holding this mutex, which is only deadlock-free
//! because nothing ever does the reverse. VerifyHeader below deliberately
//! does NOT take this mutex -- it already runs with cs_main held (via
//! ContextualCheckBlockHeader) and taking it there would create exactly
//! that reverse nesting. It's a read-only, non-mutating trunk check, so the
//! narrow race with a concurrent commit/rewind is a possible spurious
//! fail-closed rejection, not a correctness violation -- see VerifyHeader's
//! definition for the full rationale.
Mutex& GetCtamTrunkMutex();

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
    bool VerifyHeader(const CBlockHeader& header, int expected_trunk_height, const uint256& expected_trunk_hash) const;

private:
    CtamMiningOptions m_options;
};

} // namespace node

#endif // BITCOIN_NODE_CTAM_MINER_H
