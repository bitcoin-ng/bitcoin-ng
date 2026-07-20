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

#include <stdexcept>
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

ReplayRun BuildReplayRun(const std::vector<CBlockHeader>& headers, int base_height)
{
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

    const auto status{client.Status()};
    if (matches_target(status)) return;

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
                if (ancestor != ctam_tip) {
                    client.Rewind(*status.bng_height, *status.bng_block_hash,
                                  static_cast<uint64_t>(ancestor->nHeight), ancestor->GetBlockHash().ToString(),
                                  /*num_of_commits=*/*status.bng_height - static_cast<uint64_t>(ancestor->nHeight));
                }
                const auto headers{WITH_LOCK(::cs_main, return CollectHeadersAfter(ancestor, target))};
                const auto run{BuildReplayRun(headers, ancestor->nHeight)};
                client.ReplayAndCommitRun(run.steps);
                if (matches_target(client.Status())) return;
            } catch (const std::exception& e) {
                LogWarning("CTAM rewind to height %d failed, falling back to reset+replay: %s\n", ancestor->nHeight, e.what());
            }
        }
    }

    const auto reset{client.AdminReset(CTAMDifficultyTriple::DEFAULT_MAJOR_CONTEXT_SIZE)};
    if (reset.status != "reset") {
        throw std::runtime_error("CTAM reset failed while aligning to target");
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
    const auto run{BuildReplayRun(headers, /*base_height=*/0)};
    client.ReplayAndCommitRun(run.steps);
    if (!matches_target(client.Status())) {
        throw std::runtime_error("CTAM reset+replay did not converge to the target BNG chain prefix");
    }
}

CtamNodeSync::CtamNodeSync(const CTAMClientOptions& client_options)
    : m_client{client_options}
{
}

void CtamNodeSync::EnsureAlignedTo(ChainstateManager& chainman, const CBlockIndex* target)
{
    LOCK(GetCtamTrunkMutex());
    EnsureCtamAlignedTo(chainman, target, m_client);
}

void CtamNodeSync::CommitConnectedBlock(const CBlockIndex* pindex) noexcept
{
    if (pindex == nullptr) return;
    try {
        LOCK(GetCtamTrunkMutex());
        const CBlockHeader header{pindex->GetBlockHeader()};
        const CTAMDifficultyTriple difficulty{BuildCtamDifficulty(header)};
        const auto status{m_client.EnsureContextSize(difficulty.major_ctam_difficulty_context_size)};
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
        m_client.ReplayAndCommitRun(std::span{&step, 1});
    } catch (const std::exception& e) {
        // CTAM is a derived cache, never authoritative (see
        // persistence-n-reconciliation.md Contract #1): a failed commit here
        // just means CTAM-checked validation degrades fail-closed until the
        // node restarts and EnsureAlignedTo repairs it -- not a reason to
        // fail block connection itself.
        LogError("CTAM commit-on-connect failed for BNG height %d (%s): %s\n",
                  pindex->nHeight, pindex->GetBlockHash().ToString(), e.what());
    }
}

void CtamNodeSync::RewindDisconnectedBlock(const CBlockIndex* pindex) noexcept
{
    if (pindex == nullptr || pindex->pprev == nullptr) return;
    try {
        LOCK(GetCtamTrunkMutex());
        const auto status{m_client.Status()};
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
            m_client.AdminReset(status.context_size);
            return;
        }
        m_client.Rewind(static_cast<uint64_t>(pindex->nHeight), pindex->GetBlockHash().ToString(),
                        static_cast<uint64_t>(pindex->nHeight - 1), pindex->pprev->GetBlockHash().ToString(),
                        /*num_of_commits=*/1);
    } catch (const std::exception& e) {
        LogError("CTAM rewind-on-disconnect failed for BNG height %d (%s): %s\n",
                  pindex->nHeight, pindex->GetBlockHash().ToString(), e.what());
    }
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
    m_sync.CommitConnectedBlock(pindex);
}

void CtamChainNotifications::BlockDisconnected(const std::shared_ptr<const CBlock>& block, const CBlockIndex* pindex)
{
    m_sync.RewindDisconnectedBlock(pindex);
}

} // namespace node
