// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <node/ctam_sync.h>

#include <chainparams.h>
#include <consensus/params.h>

#include <chain.h>
#include <crypto/ctam_mining.h>
#include <crypto/ctam_trunk_identity.h>
#include <kernel/notifications_interface.h>
#include <logging.h>
#include <node/blockstorage.h>
#include <node/ctam_miner.h>
#include <primitives/block.h>
#include <sync.h>
#include <uint256.h>
#include <util/translation.h>
#include <validation.h>

#include <algorithm>
#include <memory>
#include <stdexcept>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace node {
namespace {

//! Oldest-first headers for the blocks strictly after `base` (exclusive)
//! through `target` (inclusive). Reads only CBlockIndex::GetBlockHeader(),
//! never a full block, so this works on a pruned node. Caller must hold
//! cs_main.
std::vector<const CBlockIndex*> CollectIndicesAfter(const CBlockIndex* base, const CBlockIndex* target)
{
    std::vector<const CBlockIndex*> indices;
    for (const CBlockIndex* walk{target}; walk != base; walk = walk->pprev) {
        if (walk == nullptr) {
            throw std::runtime_error("CTAM alignment target is not a descendant of the given base index");
        }
        indices.push_back(walk);
    }
    std::reverse(indices.begin(), indices.end());
    return indices;
}

//! Owning storage + CtamReplayStep run for a contiguous oldest-first header
//! list starting immediately after height `base_height`.
struct ReplayRun {
    std::vector<CtamHeaderMiningWork> works;
    std::vector<CtamRestClient::CtamReplayStep> steps;
};

ReplayRun BuildReplayRun(const std::vector<const CBlockIndex*>& indices, int epoch_length)
{
    if (epoch_length <= 0) {
        throw std::runtime_error("CTAM replay requires a positive difficulty epoch length");
    }
    ReplayRun run;
    run.works.reserve(indices.size());
    run.steps.reserve(indices.size());
    for (const CBlockIndex* index : indices) {
        const CBlockHeader header{index->GetBlockHeader()};
        run.works.push_back(BuildCtamHeaderMiningWork(header));
        run.steps.push_back(CtamRestClient::CtamReplayStep{
            .work_bytes = run.works.back().work_bytes,
            .difficulty = BuildCtamDifficulty(header),
            .bng_height = static_cast<uint64_t>(index->nHeight),
            .bng_block_hash = index->GetBlockHash().ToString(),
            .starts_new_epoch = index->nHeight % epoch_length == 0,
        });
    }
    return run;
}

} // namespace

// Initial state is S0 in doc/bng/gip/GIP-0003-dual-mining-difficulty/spec/08-genesis-and-height-zero.md
bool CtamIsAtInitialState(const CtamRestClient::StatusResult& status, const Consensus::Params& params)
{
    (void)params; // See the header: the network question moved to CheckCtamNetworkIdentity().
    if (!CtamStatusIsAtInitialState(status)) return false;
    // Established by the hash first; this is the invariant *given* S0, not
    // evidence for it. A response carrying both is self-contradictory, and
    // refusing it is fail-closed.
    return !status.bng_height && !status.bng_block_hash;
}

// See the header for what this establishes.
void CommitCtamGenesis(CtamRestClient& client, const CChainParams& chainparams)
{
    const auto status{client.Status()};
    if (!CtamIsAtInitialState(status, chainparams.GetConsensus())) {
        throw std::runtime_error(
            "CTAM trunk is not at its initial state; genesis can only be committed onto S0");
    }

    const CBlockHeader genesis{chainparams.GenesisBlock()};
    const uint256 genesis_hash{chainparams.GetConsensus().hashGenesisBlock};
    const auto work{BuildCtamHeaderMiningWork(genesis)};
    const CtamRestClient::CtamReplayStep step{
        .work_bytes = work.work_bytes,
        .difficulty = BuildCtamDifficulty(genesis),
        .bng_height = 0,
        .bng_block_hash = genesis_hash.ToString(),
        .starts_new_epoch = true,
    };
    client.ReplayAndCommitRun(
        std::span{&step, 1},
        [&](const CtamRestClient::CtamReplayStep&, const std::array<unsigned char, CtamRestClient::OUTPUT_SIZE>& digest) {
            if (uint256{digest} != genesis_hash) {
                throw std::runtime_error(strprintf(
                    "CTAM derived genesis %s from its initial trunk state, expected %s",
                    uint256{digest}.ToString(), genesis_hash.ToString()));
            }
        });
}

bool CheckCtamNetworkIdentity(const CtamRestClient::StatusResult& status, const Consensus::Params& params)
{
    // Networks with no CTAM identity of their own pin nothing, so there is
    // nothing to compare against. Consensus::Params documents the empty digest
    // as exactly that opt-out.
    if (params.ctam_resize_seed_blob_sha256.empty()) return true;

    const auto pinned_blob{CtamTrunkHashFromHex(params.ctam_resize_seed_blob_sha256)};
    if (!pinned_blob) return false; // A malformed pin is a broken build, not a matching server.

    return status.network_s0_hash == ComputeCtamS0(params.ctam_trunk_s0_tag,
                                                   *pinned_blob,
                                                   params.ctam_seed_empty_trunk);
}

std::string CtamNetworkIdentityMismatchMessage(const CtamRestClient::StatusResult& status,
                                               const Consensus::Params& params)
{
    const auto pinned_blob{CtamTrunkHashFromHex(params.ctam_resize_seed_blob_sha256)};
    const std::string expected{
        pinned_blob ? CtamTrunkHashToHex(ComputeCtamS0(params.ctam_trunk_s0_tag,
                                                       *pinned_blob,
                                                       params.ctam_seed_empty_trunk))
                    : std::string{"<this build's pinned seed blob digest is not 64 hex characters>"}};

    // One hash comparison cannot say *which* input differs, so report the four
    // inputs beside it: the operator's next step is to edit a config file, and
    // three of the four are visible in the server's own answer.
    return strprintf(
        "This CTAM server is configured for a different network.\n"
        "  network_s0_hash reported by the server:      %s\n"
        "  network_s0_hash from this node's chainparams: %s\n"
        "The four inputs to that value, this node's pin versus the server's report:\n"
        "  domain tag:         %s (the server does not report its own)\n"
        "  floor context size: %u (the server reports min_context_size %u)\n"
        "  seed blob digest:   %s\n"
        "                  vs. %s\n"
        "  seed_empty_trunk:   %s vs. %s (`always_preseed_random_state` in the server's config.toml)\n"
        "Fix the configuration on one side; there is no mode in which these interoperate.",
        CtamTrunkHashToHex(status.network_s0_hash), expected,
        params.ctam_trunk_s0_tag,
        CTAM_S0_FLOOR_CONTEXT_SIZE, status.min_context_size,
        params.ctam_resize_seed_blob_sha256,
        status.resize_seed_blob_sha256,
        params.ctam_seed_empty_trunk ? "true" : "false",
        status.seed_empty_trunk ? "true" : "false");
}

void EnsureCtamAlignedTo(ChainstateManager& chainman, const CBlockIndex* target, CtamRestClient& client)
{
    if (target == nullptr) {
        throw std::runtime_error("Cannot align CTAM to a null block index");
    }

    const auto matches_target = [&](const CtamRestClient::StatusResult& status) {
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
        // Height 0 is an ordinary rewind target: genesis is committed, so the
        // journal holds its entry and landing on it is a pure pop. Only a
        // rewind *below* genesis -- to S0 -- has no checkpoint to name, and
        // nothing here asks for one.
        if (ancestor != nullptr) {
            try {
                const CBlockIndex* replay_base{ancestor};
                if (ancestor != ctam_tip) {
                    if (status.rewind_usable_depth == 0 ||
                        (!status.rewind_oldest_height && !status.rewind_can_reach_s0)) {
                        throw std::runtime_error("CTAM has no usable rewind checkpoint");
                    }
                    // A journal that bottoms out at S0 reports no oldest
                    // checkpoint block, because its last operand undoes genesis
                    // and genesis's parent is a state, not a block. That is the
                    // deepest runway there is, so every height is in range.
                    const uint64_t oldest_usable_height{status.rewind_oldest_height.value_or(0)};
                    if (oldest_usable_height > static_cast<uint64_t>(ancestor->nHeight)) {
                        throw std::runtime_error(strprintf(
                            "CTAM common ancestor height %u predates its oldest usable checkpoint at height %u",
                            ancestor->nHeight, oldest_usable_height));
                    }

                    // A fast-forward commit can span up to one 16-block
                    // segment. If the requested ancestor lands inside it,
                    // there is no operand at that exact height: walk backward
                    // by at most one segment to the nearest real checkpoint,
                    // rewind there, then replay the prefix to the ancestor.
                    const int lowest_candidate_height{std::max<int>(
                        static_cast<int>(oldest_usable_height),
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
                const auto indices{WITH_LOCK(::cs_main, return CollectIndicesAfter(replay_base, target))};
                const auto run{BuildReplayRun(indices, chainman.GetConsensus().DifficultyAdjustmentInterval())};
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
    // Genesis takes the trunk from S0 to S1 and is committed on its own, so the
    // replay below starts at height 1 with a trunk that already names a block.
    CommitCtamGenesis(client, chainman.GetParams());

    // Walk to genesis directly rather than via chainman.ActiveChain().Genesis():
    // `target` may not be on the active chain (a branch under test, or a
    // just-disconnected side chain), and pprev is safe to walk without
    // cs_main (immutable once set).
    const CBlockIndex* genesis{target};
    while (genesis->pprev != nullptr) {
        genesis = genesis->pprev;
    }
    const auto indices{WITH_LOCK(::cs_main, return CollectIndicesAfter(genesis, target))};
    const auto run{BuildReplayRun(indices, chainman.GetConsensus().DifficultyAdjustmentInterval())};
    client.ReplayAndCommitRun(run.steps);
    if (!matches_target(client.Status())) {
        throw std::runtime_error("CTAM reset+replay did not converge to the target BNG chain prefix");
    }
}

CtamChainRebuildSession::CtamChainRebuildSession(ChainstateManager& chainman)
{
    CtamMiningBackend* backend{chainman.GetCtamMiningBackend()};
    if (backend == nullptr) {
        LogWarning("Block import cannot rebuild block identity: no CTAM backend is initialized\n");
        return;
    }
    m_endpoint = backend->Endpoint();
    CtamRestClient& client{*backend->SharedClient()};

    // Held for the whole session: it advances a retained branch and commits to
    // the trunk across many blocks, and nothing else may write the trunk in
    // between. Taking it before touching the daemon also means the ordering is
    // trunk-mutex-then-cs_main throughout, the direction reconciliation
    // already uses (see GetCtamTrunkMutex()'s lock-ordering invariant).
    GetCtamTrunkMutex().lock();
    m_locked = true;

    try {
        const uint256 genesis_hash{chainman.GetConsensus().hashGenesisBlock};
        const auto status{client.Status()};

        uint64_t base_height{0};
        std::string base_hash{genesis_hash.ToString()};
        bool trunk_is_usable{false};
        if (status.bng_height && status.bng_block_hash) {
            const auto trunk_hash{uint256::FromHex(*status.bng_block_hash)};
            const CBlockIndex* trunk_index{
                trunk_hash ? WITH_LOCK(::cs_main, return chainman.m_blockman.LookupBlockIndex(*trunk_hash)) : nullptr};
            if (trunk_index != nullptr && trunk_index->nHeight == static_cast<int>(*status.bng_height)) {
                base_height = *status.bng_height;
                base_hash = *status.bng_block_hash;
                trunk_is_usable = true;
            }
        }

        if (!trunk_is_usable) {
            // The trunk describes a chain this node cannot interpret -- the
            // ordinary case being -reindex, which discarded the very index the
            // trunk was derived from. Persist the empty base before the rebuild
            // so a crash part-way through cannot resurrect it.
            LogInfo("Block import: resetting the CTAM trunk to its initial state to rebuild block identity from BNG genesis");
            const auto reset{client.AdminReset(CTAMDifficultyTriple::DEFAULT_MAJOR_CONTEXT_SIZE, /*persist=*/true)};
            if (reset.status != "reset" || !reset.persisted || !reset.state_in_sync) {
                throw std::runtime_error("CTAM durable reset failed at the start of a chain rebuild");
            }
            InvalidateCtamVerificationBranches(m_endpoint);
            // The rebuild derives every id after its base, so its base must be
            // a committed block. Genesis's own id is configuration, not a
            // rebuild output: commit it here and rebuild from height 1.
            CommitCtamGenesis(client, chainman.GetParams());
            base_height = 0;
            base_hash = genesis_hash.ToString();
        }

        m_rebuild = std::make_unique<CtamChainRebuild>(client, base_height, base_hash);
        LogInfo("Block import: rebuilding block identity on a CTAM overlay branch based at BNG height %d (%s)",
                base_height, base_hash);
    } catch (const std::exception& e) {
        // Degrades to the pre-rebuild behaviour: every block goes through the
        // ordinary per-header path, which for a wiped index will not get far.
        // Loud, because that is a reindex that will not finish.
        LogError("Block import could not start a CTAM chain rebuild: %s\n", e.what());
        m_rebuild.reset();
    }
}

CtamChainRebuildSession::~CtamChainRebuildSession()
{
    // Never commits here: Finish() is the caller's to make, and an unfinished
    // session leaves the trunk on a shorter prefix of the same chain.
    m_rebuild.reset();
    if (!m_endpoint.empty()) InvalidateCtamVerificationBranches(m_endpoint);
    if (m_locked) GetCtamTrunkMutex().unlock();
}

void CtamChainRebuildSession::Abandon() noexcept
{
    m_rebuild.reset();
}

void FinishCtamChainImport(ChainstateManager& chainman)
{
    CtamMiningBackend* backend{chainman.GetCtamMiningBackend()};
    if (backend == nullptr) return;
    const CBlockIndex* target{WITH_LOCK(::cs_main, return chainman.ActiveChain().Tip())};
    if (target == nullptr) return;
    try {
        LOCK(GetCtamTrunkMutex());
        EnsureCtamAlignedTo(chainman, target, *backend->SharedClient());
        InvalidateCtamVerificationBranches(backend->Endpoint());
    } catch (const std::exception& e) {
        chainman.GetNotifications().fatalError(strprintf(
            _("Failed to align CTAM trunk state to the chain after importing blocks: %s"), e.what()));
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

bool CtamNodeSync::ImporterOwnsTrunk() const
{
    // While ImportBlocks runs, the chain rebuild it drives is the only writer
    // of the trunk: it advances one overlay branch across many blocks and
    // commits on a segment cadence, so between commits the trunk deliberately
    // sits behind the tip. A steady-state hook firing in that window would
    // read that lag as divergence and either replay a block onto the wrong
    // state or reset the rebuild out from under itself. The import aligns the
    // trunk to the active tip when it finishes (FinishCtamChainImport).
    return m_chainman.m_blockman.m_ctam_rebuild_in_progress;
}

void CtamNodeSync::CommitConnectedBlock(const CBlockIndex* pindex) noexcept
{
    if (pindex == nullptr) return;
    if (ImporterOwnsTrunk()) return;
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
        if (pindex->nHeight == 0) {
            // Genesis's parent state is S0, which no checkpoint names, so this
            // is the one commit whose base is asserted by identity rather than
            // by a (height, hash) pair. CommitCtamGenesis makes that assertion.
            CommitCtamGenesis(*m_client, m_chainman.GetParams());
            InvalidateCtamVerificationBranches(m_endpoint);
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
    if (ImporterOwnsTrunk()) return;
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
    if (ImporterOwnsTrunk()) return;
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
        if (distance > status.rewind_usable_depth ||
            status.pending_context_resizes != 0 ||
            first_connected->nMajorWorkCtxSize != fork->nMajorWorkCtxSize) {
            // History exhaustion and a pivot that itself consumes a context
            // resize use the general ordered reconciler.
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
    if (ImporterOwnsTrunk()) return;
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
