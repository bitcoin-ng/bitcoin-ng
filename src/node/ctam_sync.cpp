// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <node/ctam_sync.h>

#include <chain.h>
#include <crypto/ctam_mining.h>
#include <logging.h>
#include <node/ctam_miner.h>
#include <primitives/block.h>
#include <sync.h>
#include <uint256.h>
#include <validation.h>

#include <algorithm>
#include <stdexcept>
#include <mutex>
#include <utility>
#include <vector>

namespace node {
namespace {

//! Oldest-first headers for the blocks strictly after `base` (exclusive)
//! through `target` (inclusive). Reads only CBlockIndex::GetBlockHeader(),
//! never a full block, so this works on a pruned node. Caller must hold
//! cs_main.
std::vector<CBlockHeader> CollectHeadersAfter(const CBlockIndex* base, const CBlockIndex* target)
{
    std::vector<const CBlockIndex*> indices;
    for (const CBlockIndex* walk{target}; walk != base; walk = walk->pprev) {
        if (walk == nullptr) {
            throw std::runtime_error("CTAM alignment target is not a descendant of the given base index");
        }
        indices.push_back(walk);
    }
    std::vector<CBlockHeader> headers;
    headers.reserve(indices.size());
    for (auto it = indices.rbegin(); it != indices.rend(); ++it) {
        headers.push_back((*it)->GetBlockHeader());
    }
    return headers;
}

//! Owning storage + CtamReplayStep run for a contiguous oldest-first header
//! list starting immediately after height `base_height`.
struct ReplayRun {
    std::vector<CtamHeaderMiningWork> works;
    std::vector<CtamRestClient::CtamReplayStep> steps;
};

ReplayRun BuildReplayRun(const std::vector<CBlockHeader>& headers, int base_height, int epoch_length)
{
    if (epoch_length <= 0) {
        throw std::runtime_error("CTAM replay requires a positive difficulty epoch length");
    }
    ReplayRun run;
    run.works.reserve(headers.size());
    run.steps.reserve(headers.size());
    int height{base_height};
    for (const CBlockHeader& header : headers) {
        ++height;
        run.works.push_back(BuildCtamHeaderMiningWork(header));
        run.steps.push_back(CtamRestClient::CtamReplayStep{
            .work_bytes = run.works.back().work_bytes,
            .difficulty = BuildCtamDifficulty(header),
            .bng_height = static_cast<uint64_t>(height),
            .bng_block_hash = header.GetHash().ToString(),
            .starts_new_epoch = height % epoch_length == 0,
        });
    }
    return run;
}

//! True iff `status` already carries the reset null-metadata state that is
//! the canonical trunk state for BNG height 0 (see RequireCtamTrunkState,
//! node/ctam_miner.cpp).
bool IsCtamZeroBlockState(const CtamRestClient::StatusResult& status)
{
    return status.trunk_key == 0 && !status.bng_height && !status.bng_block_hash;
}

} // namespace

void EnsureCtamAlignedTo(ChainstateManager& chainman, const CBlockIndex* target, CtamRestClient& client)
{
    if (target == nullptr) {
        throw std::runtime_error("Cannot align CTAM to a null block index");
    }

    const auto matches_target = [&](const CtamRestClient::StatusResult& status) {
        if (target->nHeight == 0 && IsCtamZeroBlockState(status)) {
            return true;
        }
        return status.bng_height && *status.bng_height == static_cast<uint64_t>(target->nHeight) &&
               status.bng_block_hash && *status.bng_block_hash == target->GetBlockHash().ToString();
    };

    auto status{client.Status()};
    if (matches_target(status)) {
        if (status.state_in_sync) return;
        const auto saved{client.AdminSaveState()};
        if (saved.status != "saved") {
            throw std::runtime_error("CTAM persistence repair did not report saved status");
        }
        status = client.Status();
        if (matches_target(status) && status.state_in_sync) return;
        throw std::runtime_error("CTAM persistence remained out of sync after explicit save");
    }

    if (status.bng_height && status.bng_block_hash) {
        const auto ctam_tip_hash{uint256::FromHex(*status.bng_block_hash)};
        const CBlockIndex* ctam_tip{ctam_tip_hash ? WITH_LOCK(::cs_main, return chainman.m_blockman.LookupBlockIndex(*ctam_tip_hash)) : nullptr};
        // LastCommonAncestor only walks pprev pointers, which are immutable
        // once a CBlockIndex is created, so this doesn't need cs_main.
        const CBlockIndex* ancestor{ctam_tip ? LastCommonAncestor(ctam_tip, target) : nullptr};
        // A rewind to the pre-first-commit state is a genesis-boundary 409 by
        // contract, so only rewind to ancestors at height >= 1.
        if (ancestor != nullptr && ancestor->nHeight > 0) {
            try {
                const CBlockIndex* replay_base{ancestor};
                if (ancestor != ctam_tip) {
                    if (status.rewind_usable_depth == 0 || !status.rewind_oldest_height) {
                        throw std::runtime_error("CTAM has no usable rewind checkpoint");
                    }
                    if (*status.rewind_oldest_height > static_cast<uint64_t>(ancestor->nHeight)) {
                        throw std::runtime_error(strprintf(
                            "CTAM common ancestor height %u predates its oldest usable checkpoint at height %u",
                            ancestor->nHeight, *status.rewind_oldest_height));
                    }

                    // A fast-forward commit can span up to one 16-block
                    // segment. If the requested ancestor lands inside it,
                    // there is no operand at that exact height: walk backward
                    // by at most one segment to the nearest real checkpoint,
                    // rewind there, then replay the prefix to the ancestor.
                    const int lowest_candidate_height{std::max<int>(
                        static_cast<int>(*status.rewind_oldest_height),
                        ancestor->nHeight - static_cast<int>(CtamRestClient::MAX_REPLAY_SEGMENT_BLOCKS - 1))};
                    bool rewound{false};
                    for (int height{ancestor->nHeight}; height >= lowest_candidate_height; --height) {
                        const CBlockIndex* candidate{ancestor->GetAncestor(height)};
                        try {
                            client.Rewind(*status.bng_height, *status.bng_block_hash, ctam_tip->nMajorWorkCtxSize,
                                          static_cast<uint64_t>(candidate->nHeight), candidate->GetBlockHash().ToString(),
                                          candidate->nMajorWorkCtxSize);
                            replay_base = candidate;
                            rewound = true;
                            break;
                        } catch (const CtamRestError& e) {
                            if (!e.IsProblem("rewind-history-mismatch") &&
                                !e.IsProblem("rewind-history-unavailable")) {
                                throw;
                            }
                        }
                    }
                    if (!rewound) {
                        throw std::runtime_error(strprintf(
                            "CTAM retained no rewind checkpoint in the segment ending at common ancestor height %u",
                            ancestor->nHeight));
                    }
                }
                const auto headers{WITH_LOCK(::cs_main, return CollectHeadersAfter(replay_base, target))};
                const auto run{BuildReplayRun(headers, replay_base->nHeight,
                                              chainman.GetConsensus().DifficultyAdjustmentInterval())};
                client.ReplayAndCommitRun(run.steps);
                if (matches_target(client.Status())) return;
            } catch (const std::exception& e) {
                LogWarning("CTAM rewind to height %d failed, falling back to reset+replay: %s\n", ancestor->nHeight, e.what());
            }
        }
    }

    // Persist the empty base before replay so a crash part-way through repair
    // cannot resurrect the discarded trunk.
    const auto reset{client.AdminReset(CTAMDifficultyTriple::DEFAULT_MAJOR_CONTEXT_SIZE, /*persist=*/true)};
    if (reset.status != "reset" || !reset.persisted || !reset.state_in_sync) {
        throw std::runtime_error("CTAM durable reset failed while aligning to target");
    }
    // Walk to genesis directly rather than via chainman.ActiveChain().Genesis():
    // `target` may not be on the active chain (a branch under test, or a
    // just-disconnected side chain), and pprev is safe to walk without
    // cs_main (immutable once set).
    const CBlockIndex* genesis{target};
    while (genesis->pprev != nullptr) {
        genesis = genesis->pprev;
    }
    const auto headers{WITH_LOCK(::cs_main, return CollectHeadersAfter(genesis, target))};
    const auto run{BuildReplayRun(headers, /*base_height=*/0,
                                  chainman.GetConsensus().DifficultyAdjustmentInterval())};
    client.ReplayAndCommitRun(run.steps);
    if (!matches_target(client.Status())) {
        throw std::runtime_error("CTAM reset+replay did not converge to the target BNG chain prefix");
    }
}

CtamNodeSync::CtamNodeSync(ChainstateManager& chainman, std::shared_ptr<CtamRestClient> client, std::string endpoint)
    : m_chainman{chainman},
      m_client{std::move(client)},
      m_endpoint{std::move(endpoint)}
{
    if (!m_client) throw std::runtime_error("CTAM node synchronization requires the node-owned client");
}

void CtamNodeSync::EnsureAlignedTo(ChainstateManager& chainman, const CBlockIndex* target)
{
    LOCK(GetCtamTrunkMutex());
    EnsureCtamAlignedTo(chainman, target, *m_client);
    InvalidateCtamVerificationBranches(m_endpoint);
    m_dirty = false;
}

void CtamNodeSync::CommitConnectedBlock(const CBlockIndex* pindex) noexcept
{
    if (pindex == nullptr) return;
    try {
        if (!WaitForCtamMiningCancellation()) {
            throw std::runtime_error("timed out waiting for stale CTAM mining job cancellation");
        }
        if (m_dirty) {
            LOCK(GetCtamTrunkMutex());
            EnsureCtamAlignedTo(m_chainman, pindex, *m_client);
            InvalidateCtamVerificationBranches(m_endpoint);
            m_dirty = false;
            return;
        }

        // ProcessNewBlockHeaders holds cs_main across the complete
        // headers-first batch. Cross it before taking the generation mutex,
        // then retain the latter through commit so CTAM cannot clear an
        // ordered verification lineage between two headers in that batch.
        std::unique_lock<Mutex> generation_lock{GetCtamVerificationGenerationMutex(), std::defer_lock};
        {
            LOCK(::cs_main);
            generation_lock.lock();
        }
        LOCK(GetCtamTrunkMutex());
        if (m_dirty) {
            throw std::runtime_error("CTAM synchronization became dirty while preparing a connect commit");
        }
        const CBlockHeader header{pindex->GetBlockHeader()};
        const CTAMDifficultyTriple difficulty{BuildCtamDifficulty(header)};
        auto status{m_client->Status()};
        if (status.context_size != difficulty.major_ctam_difficulty_context_size) {
            if (status.pending_context_resizes != 0) {
                throw std::runtime_error("CTAM connect commit cannot replace an unattached context-size transition");
            }
            status = m_client->EnsureContextSize(difficulty.major_ctam_difficulty_context_size);
        }
        if (CtamTrunkMatchesBlock(status, pindex->nHeight, pindex->GetBlockHash(), difficulty.major_ctam_difficulty_context_size)) {
            // Already committed -- e.g. a self-mined block that
            // CtamMiningBackend::SolveHeader already committed as the
            // winner, or a previous call that partially succeeded.
            return;
        }
        const CtamHeaderMiningWork work{BuildCtamHeaderMiningWork(header)};
        const CtamRestClient::CtamReplayStep step{
            .work_bytes = work.work_bytes,
            .difficulty = difficulty,
            .bng_height = static_cast<uint64_t>(pindex->nHeight),
            .bng_block_hash = pindex->GetBlockHash().ToString(),
        };
        m_client->ReplayAndCommitRun(std::span{&step, 1});
        InvalidateCtamVerificationBranches(m_endpoint);
    } catch (const std::exception& e) {
        // CTAM is a derived cache, never authoritative (see
        // persistence-n-reconciliation.md Contract #1): a failed commit here
        // just means CTAM-checked validation degrades fail-closed until the
        // node restarts and EnsureAlignedTo repairs it -- not a reason to
        // fail block connection itself.
        LogError("CTAM commit-on-connect failed for BNG height %d (%s): %s\n",
                  pindex->nHeight, pindex->GetBlockHash().ToString(), e.what());
        m_dirty = true;
    }
}

void CtamNodeSync::RewindDisconnectedBlock(const CBlockIndex* pindex) noexcept
{
    if (pindex == nullptr || pindex->pprev == nullptr) return;
    try {
        if (!WaitForCtamMiningCancellation()) {
            throw std::runtime_error("timed out waiting for stale CTAM mining job cancellation");
        }
        LOCK(GetCtamTrunkMutex());
        const auto status{m_client->Status()};
        if (status.status != "running" ||
            !status.bng_height || *status.bng_height != static_cast<uint64_t>(pindex->nHeight) ||
            !status.bng_block_hash || *status.bng_block_hash != pindex->GetBlockHash().ToString()) {
            // Trunk isn't sitting at the block being disconnected (e.g. the
            // matching commit already failed and was never applied) --
            // nothing to undo here.
            return;
        }
        if (pindex->nHeight == 1) {
            // Rewind's contract forbids targeting height 0 (the genesis
            // null-metadata boundary); reset is the only way back to it.
            const auto reset{m_client->AdminReset(status.context_size, /*persist=*/true)};
            if (reset.status != "reset" || !reset.persisted || !reset.state_in_sync) {
                throw std::runtime_error("CTAM durable reset failed at the genesis boundary");
            }
            InvalidateCtamVerificationBranches(m_endpoint);
            return;
        }
        m_client->Rewind(static_cast<uint64_t>(pindex->nHeight), pindex->GetBlockHash().ToString(), pindex->nMajorWorkCtxSize,
                         static_cast<uint64_t>(pindex->nHeight - 1), pindex->pprev->GetBlockHash().ToString(), pindex->pprev->nMajorWorkCtxSize,
                         /*num_of_commits=*/1);
        InvalidateCtamVerificationBranches(m_endpoint);
    } catch (const std::exception& e) {
        LogError("CTAM rewind-on-disconnect failed for BNG height %d (%s): %s\n",
                  pindex->nHeight, pindex->GetBlockHash().ToString(), e.what());
        m_dirty = true;
    }
}

void CtamNodeSync::CommitReorgPivot(const std::vector<const CBlockIndex*>& disconnected,
                                    const CBlockIndex* first_connected) noexcept
{
    if (disconnected.empty()) {
        CommitConnectedBlock(first_connected);
        return;
    }
    if (first_connected == nullptr || disconnected.back() == nullptr || disconnected.back()->pprev == nullptr) {
        m_dirty = true;
        return;
    }

    try {
        if (!WaitForCtamMiningCancellation()) {
            throw std::runtime_error("timed out waiting for stale CTAM mining job cancellation");
        }
        LOCK(GetCtamTrunkMutex());
        if (m_dirty) {
            EnsureCtamAlignedTo(m_chainman, first_connected, *m_client);
            InvalidateCtamVerificationBranches(m_endpoint);
            m_dirty = false;
            return;
        }

        const CBlockIndex* old_tip{disconnected.front()};
        const CBlockIndex* fork{disconnected.back()->pprev};
        const auto status{m_client->Status()};
        if (!CtamTrunkMatchesBlock(status, old_tip->nHeight, old_tip->GetBlockHash(), old_tip->nMajorWorkCtxSize)) {
            throw std::runtime_error("CTAM trunk is not at the disconnected reorg tip");
        }

        const uint64_t distance{static_cast<uint64_t>(old_tip->nHeight - fork->nHeight)};
        if (fork->nHeight == 0 || distance > status.rewind_usable_depth ||
            status.pending_context_resizes != 0 ||
            first_connected->nMajorWorkCtxSize != fork->nMajorWorkCtxSize) {
            // Genesis-boundary, history exhaustion, and a pivot that itself
            // consumes a context resize use the general ordered reconciler.
            EnsureCtamAlignedTo(m_chainman, first_connected, *m_client);
            InvalidateCtamVerificationBranches(m_endpoint);
            m_dirty = false;
            return;
        }

        const uint64_t rewind_branch{m_client->CreateBranch(*status.bng_height, *status.bng_block_hash)};
        const auto rewound{m_client->RewindBranch(
            rewind_branch,
            static_cast<uint64_t>(old_tip->nHeight), old_tip->GetBlockHash().ToString(), old_tip->nMajorWorkCtxSize,
            static_cast<uint64_t>(fork->nHeight), fork->GetBlockHash().ToString(), fork->nMajorWorkCtxSize,
            distance)};
        if (rewound.status != "rewound" ||
            rewound.branch_key != rewind_branch ||
            rewound.tip_height != static_cast<uint64_t>(old_tip->nHeight) ||
            rewound.tip_block_hash != old_tip->GetBlockHash().ToString() ||
            rewound.back_to_height != static_cast<uint64_t>(fork->nHeight) ||
            rewound.back_to_block_hash != fork->GetBlockHash().ToString() ||
            rewound.num_of_commits != distance ||
            rewound.context_size != fork->nMajorWorkCtxSize) {
            throw std::runtime_error("CTAM reorg pivot returned metadata for the wrong fork-point state");
        }

        const CBlockHeader header{first_connected->GetBlockHeader()};
        const auto work{BuildCtamHeaderMiningWork(header)};
        const auto replacement{m_client->PostCtaSha256Message(
            work.work_bytes, BuildCtamDifficulty(header), /*keep_branch=*/true, rewind_branch,
            *status.bng_height, *status.bng_block_hash)};
        if (!replacement.branch_kept || replacement.branch_key == 0) {
            throw std::runtime_error("CTAM reorg pivot did not retain the replacement branch");
        }
        const auto commit{m_client->CommitBranch(
            replacement.branch_key,
            static_cast<uint64_t>(first_connected->nHeight),
            first_connected->GetBlockHash().ToString())};
        if (commit.status != "committed") {
            throw std::runtime_error("CTAM replacement commit failed with status: " + commit.status);
        }
        if (!CtamTrunkMatchesBlock(m_client->Status(), first_connected->nHeight,
                                   first_connected->GetBlockHash(), first_connected->nMajorWorkCtxSize)) {
            throw std::runtime_error("CTAM replacement commit did not converge to the first adopted block");
        }
        InvalidateCtamVerificationBranches(m_endpoint);
        m_dirty = false;
    } catch (const std::exception& e) {
        LogError("CTAM atomic reorg pivot failed at BNG height %d (%s): %s\n",
                 first_connected->nHeight, first_connected->GetBlockHash().ToString(), e.what());
        m_dirty = true;
    }
}

void CtamNodeSync::RepairActiveTip() noexcept
{
    try {
        const CBlockIndex* target{WITH_LOCK(::cs_main, return m_chainman.ActiveChain().Tip())};
        if (target == nullptr) return;
        if (!WaitForCtamMiningCancellation()) {
            throw std::runtime_error("timed out waiting for stale CTAM mining job cancellation");
        }

        // When both sides of a reorg are known, atomically consume the
        // disconnected suffix plus the first adopted block. This preserves a
        // real-chain checkpoint throughout the pivot and leaves one rewind
        // operand per subsequently adopted block.
        const auto status{m_client->Status()};
        if (status.bng_height && status.bng_block_hash) {
            const auto old_hash{uint256::FromHex(*status.bng_block_hash)};
            const CBlockIndex* old_tip{old_hash ? WITH_LOCK(::cs_main, return m_chainman.m_blockman.LookupBlockIndex(*old_hash)) : nullptr};
            const CBlockIndex* fork{old_tip ? LastCommonAncestor(old_tip, target) : nullptr};
            if (fork != nullptr && fork != old_tip && fork != target && fork->nHeight > 0) {
                std::vector<const CBlockIndex*> disconnected;
                for (const CBlockIndex* walk{old_tip}; walk != fork; walk = walk->pprev) {
                    disconnected.push_back(walk);
                }
                const CBlockIndex* first_connected{target->GetAncestor(fork->nHeight + 1)};
                CommitReorgPivot(disconnected, first_connected);
                if (m_dirty) {
                    throw std::runtime_error("atomic CTAM reorg pivot did not complete");
                }
            }
        }

        LOCK(GetCtamTrunkMutex());
        EnsureCtamAlignedTo(m_chainman, target, *m_client);
        InvalidateCtamVerificationBranches(m_endpoint);
        m_dirty = false;
    } catch (const std::exception& e) {
        LogError("CTAM active-tip repair failed: %s\n", e.what());
        m_dirty = true;
    }
}

void CtamNodeSync::EnsureProducerReady(uint32_t required_context_size)
{
    AssertLockNotHeld(::cs_main);
    RepairActiveTip();
    if (m_dirty) {
        throw std::runtime_error("CTAM producer barrier could not align the trunk to the active BNG tip");
    }

    LOCK(GetCtamTrunkMutex());
    auto status{m_client->Status()};
    if (status.pending_context_resizes > 1) {
        throw std::runtime_error("CTAM producer barrier found multiple unattached context-size transitions");
    }
    if (status.context_size != required_context_size) {
        if (status.pending_context_resizes != 0) {
            throw std::runtime_error("CTAM producer barrier cannot replace an unattached context-size transition");
        }
        status = m_client->EnsureContextSize(required_context_size);
        if (status.pending_context_resizes != 1) {
            throw std::runtime_error("CTAM context resize did not prepare exactly one child transition");
        }
    }
    if (status.context_size != required_context_size) {
        throw std::runtime_error("CTAM producer barrier did not reach the required child context size");
    }
}

bool CtamNodeSync::TrunkIncludes(const CBlockIndex* pindex) noexcept
{
    if (pindex == nullptr) return false;
    try {
        LOCK(GetCtamTrunkMutex());
        const auto status{m_client->Status()};
        if (!status.bng_height || !status.bng_block_hash ||
            *status.bng_height < static_cast<uint64_t>(pindex->nHeight)) {
            return false;
        }
        const auto hash{uint256::FromHex(*status.bng_block_hash)};
        const CBlockIndex* trunk{hash ? WITH_LOCK(::cs_main, return m_chainman.m_blockman.LookupBlockIndex(*hash)) : nullptr};
        return trunk != nullptr && trunk->GetAncestor(pindex->nHeight) == pindex;
    } catch (const std::exception& e) {
        LogError("CTAM trunk ancestry check failed: %s\n", e.what());
        m_dirty = true;
        return false;
    }
}

void CtamChainNotifications::ActiveTipChange(const CBlockIndex& new_tip, bool is_ibd)
{
    NotifyCtamTipChanged();
}

void CtamChainNotifications::BlockConnected(ChainstateRole role, const std::shared_ptr<const CBlock>& block, const CBlockIndex* pindex)
{
    // Validation-interface callbacks run on a dedicated background thread,
    // never with cs_main held (see CValidationInterface's class comment,
    // validationinterface.h), which is what makes it safe to call the
    // blocking-REST, !cs_main-required hooks below from here.
    if (role == ChainstateRole::BACKGROUND) {
        // The background (assumeutxo) chainstate is re-validating blocks the
        // snapshot chainstate already covers -- historical re-validation, not
        // active-chain extension. NORMAL and ASSUMEDVALID both mean "this is
        // the chainstate actually extending in real time" (the latter is what
        // the active chainstate is called once a snapshot is loaded), so both
        // get committed; only BACKGROUND is skipped. See
        // persistence-n-reconciliation.md's assumeutxo section.
        return;
    }
    if (m_reorg_repaired && m_sync.TrunkIncludes(pindex)) {
        // The first queued disconnect callback already reconciled to the
        // final active tip. Ignore the subsequently queued connect prefix
        // that is already represented by that trunk.
        return;
    }
    m_reorg_repaired = false;
    m_sync.CommitConnectedBlock(pindex);
}

void CtamChainNotifications::BlockDisconnected(const std::shared_ptr<const CBlock>& block, const CBlockIndex* pindex)
{
    // By the time this asynchronous callback runs, ActivateBestChain has
    // already selected its final active tip. Reconcile to that complete
    // transition once; later disconnect callbacks are idempotent no-ops.
    m_sync.RepairActiveTip();
    m_reorg_repaired = true;
}

void CtamChainNotifications::UpdatedBlockTip(const CBlockIndex* pindexNew, const CBlockIndex* pindexFork, bool fInitialDownload)
{
    if (m_sync.IsDirty()) m_sync.RepairActiveTip();
}

void CtamChainNotifications::BlockChecked(const std::shared_ptr<const CBlock>& block, const BlockValidationState& state)
{
    if (!state.IsValid()) {
        // A locally mined winner is committed before full body validation.
        // If that body is rejected no disconnect callback exists, so compare
        // against and repair to the actual active tip here.
        m_sync.RepairActiveTip();
    }
}

} // namespace node
