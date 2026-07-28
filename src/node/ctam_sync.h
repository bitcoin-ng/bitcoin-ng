// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_NODE_CTAM_SYNC_H
#define BITCOIN_NODE_CTAM_SYNC_H

#include <crypto/ctam_client.h>
#include <kernel/cs_main.h>
#include <validationinterface.h>

#include <memory>
#include <atomic>
#include <vector>

class CBlockIndex;
class ChainstateManager;

namespace node {

//! Reconcile CTAM's trunk to exactly match `target`'s BNG chain prefix.
//! `target` may be any block-tree index, not just the active tip (a branch
//! that never became active, e.g. while replaying test scenarios). Rewinds
//! and replays to the last common ancestor when within retained rewind
//! history; otherwise resets and replays from genesis. Headers are read from
//! the block index only (CBlockIndex::GetBlockHeader()), so this works on a
//! pruned node.
//!
//! Performs blocking CTAM REST calls proportional to the divergence between
//! CTAM's current trunk and `target` (bounded by rewind_history_depth in the
//! common case, worst-case O(target->nHeight) on reset+replay). Callers MUST
//! NOT hold cs_main across this call -- see
//! doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/reorg-n-ctam-orchestration.md.
//! Throws std::runtime_error on unrecoverable daemon failure.
void EnsureCtamAlignedTo(ChainstateManager& chainman, const CBlockIndex* target, CtamRestClient& client) LOCKS_EXCLUDED(cs_main);

//! Node-scoped CTAM trunk owner: one CtamRestClient instance, used by the
//! startup reconcile and by the steady-state tip-movement hooks below. All
//! trunk-mutating call sites across the process (this class and
//! CtamMiningBackend::SolveHeader in node/ctam_miner.cpp) share one mutex
//! (GetCtamTrunkMutex(), node/ctam_miner.h) so their
//! read-status-then-mutate sequences cannot interleave against the daemon.
//! VerifyHeader never takes the trunk mutex while validation holds cs_main;
//! it uses branch-only work with paired tip preconditions and one rebuild.
class CtamNodeSync
{
public:
    CtamNodeSync(ChainstateManager& chainman, std::shared_ptr<CtamRestClient> client, std::string endpoint);

    //! One-time startup reconciliation to `target` (normally the active
    //! tip). See EnsureCtamAlignedTo. Must not be called with cs_main held.
    void EnsureAlignedTo(ChainstateManager& chainman, const CBlockIndex* target) LOCKS_EXCLUDED(cs_main);

    //! Steady-state O(1) advance: replay-and-commit the connecting block's
    //! header onto the trunk. Idempotent no-op if the trunk already sits at
    //! pindex (e.g. a self-mined block already committed by
    //! CtamMiningBackend::SolveHeader). On failure, logs and returns rather
    //! than propagating -- CTAM is a derived cache, never authoritative
    //! (see persistence-n-reconciliation.md's Contract #1), so a failed
    //! commit here marks the derived state dirty. The validation-interface
    //! worker and the producer barrier repair it lazily; header validation
    //! remains fail-closed until that repair succeeds.
    void CommitConnectedBlock(const CBlockIndex* pindex) noexcept LOCKS_EXCLUDED(cs_main);

    //! Steady-state O(1) rewind: undo the disconnecting block's commit.
    //! Idempotent no-op if the trunk isn't currently sitting at pindex.
    //! Same fail-closed rationale as CommitConnectedBlock on failure.
    void RewindDisconnectedBlock(const CBlockIndex* pindex) noexcept LOCKS_EXCLUDED(cs_main);

    //! Atomically consume a disconnected suffix plus the first block adopted
    //! from the replacement branch. Later adopted blocks use the ordinary
    //! one-block CommitConnectedBlock path.
    void CommitReorgPivot(const std::vector<const CBlockIndex*>& disconnected,
                          const CBlockIndex* first_connected) noexcept LOCKS_EXCLUDED(cs_main);

    //! General lazy-repair entry point used after an asynchronous mutation
    //! failure or a mined winner that did not become the active tip.
    void RepairActiveTip() noexcept LOCKS_EXCLUDED(cs_main);

    //! Blocking producer barrier. Reconcile the CTAM trunk to the current BNG
    //! active tip, then prepare the context size required by that tip's next
    //! child. A size change remains pending against the parent checkpoint
    //! until the child is committed. The caller must first drain
    //! validation-interface callbacks queued by earlier tip movement.
    void EnsureProducerReady(uint32_t required_context_size) LOCKS_EXCLUDED(cs_main);

    bool IsDirty() const { return m_dirty.load(); }
    bool TrunkIncludes(const CBlockIndex* pindex) noexcept LOCKS_EXCLUDED(cs_main);

private:
    ChainstateManager& m_chainman;
    std::shared_ptr<CtamRestClient> m_client;
    std::string m_endpoint;
    std::atomic<bool> m_dirty{false};
};

//! Bridges BNG tip movement to CtamNodeSync via the validation-interface
//! signals, so trunk commits/rewinds fire once per connected/disconnected
//! block on the validation-interface worker thread -- never synchronously
//! under cs_main, and never inside consensus header validation (see "On
//! VerifyAndCommit" in reorg-n-ctam-orchestration.md).
class CtamChainNotifications final : public CValidationInterface
{
public:
    explicit CtamChainNotifications(CtamNodeSync& sync) : m_sync{sync} {}

protected:
    void ActiveTipChange(const CBlockIndex& new_tip, bool is_ibd) override;
    void UpdatedBlockTip(const CBlockIndex* pindexNew, const CBlockIndex* pindexFork, bool fInitialDownload) override LOCKS_EXCLUDED(cs_main);
    void BlockConnected(ChainstateRole role, const std::shared_ptr<const CBlock>& block, const CBlockIndex* pindex) override LOCKS_EXCLUDED(cs_main);
    void BlockDisconnected(const std::shared_ptr<const CBlock>& block, const CBlockIndex* pindex) override LOCKS_EXCLUDED(cs_main);
    void BlockChecked(const std::shared_ptr<const CBlock>& block, const BlockValidationState& state) override LOCKS_EXCLUDED(cs_main);

private:
    CtamNodeSync& m_sync;
    bool m_reorg_repaired{false};
};

} // namespace node

#endif // BITCOIN_NODE_CTAM_SYNC_H
