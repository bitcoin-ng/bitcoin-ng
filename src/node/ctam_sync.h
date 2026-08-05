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
#include <string>
#include <vector>

class CBlockIndex;
class CChainParams;
class ChainstateManager;

namespace Consensus {
struct Params;
}

namespace node {

/**
 * True iff CTAM's trunk is at **S0** -- the initial trunk state, with nothing
 * committed since its last reset.
 *
 * `trunk_hash == network_s0_hash`, both read off the same response with nothing
 * recomputed. `trunk_hash` is recorded state that chains on every commit;
 * `network_s0_hash` is a constant. They agree only where a reset left the trunk.
 *
 * It never **infers** the answer from height. S0 has none: height counts blocks
 * and no block is in it yet. See
 * doc/bng/gip/GIP-0003-dual-mining-difficulty/spec/08-genesis-and-height-zero.md.
 *
 * It does still *assert* that the checkpoint metadata is absent, and the
 * direction matters. The identity is established first, by the hash. The absent
 * metadata is then a consistency check on top of it: a trunk at S0 has had no
 * block hashed into it, a reset clears the metadata, and every commit moves the
 * identity off S0 -- so no CTAM server can report both, and one that does is
 * self-contradictory. Refusing it is fail-closed. Inferring S0 *from* absent
 * metadata is what this must never do; requiring it *given* S0 is an invariant.
 *
 * It says nothing about **history**: a reset reproduces the value, so this
 * answers "nothing committed since the last reset", never "nothing ever
 * committed". Nothing may depend on the stronger reading.
 *
 * **It says nothing about the network.** Both sides of the comparison come from
 * the server itself, so a server on another network is self-consistent and
 * passes. That question is CheckCtamNetworkIdentity()'s, answered once at
 * startup.
 *
 * `params` is retained because callers hold it and because the height-0 sites
 * around this predicate still need it; the comparison itself reads nothing from
 * it.
 */
bool CtamIsAtInitialState(const CtamRestClient::StatusResult& status, const Consensus::Params& params);

/**
 * True iff the CTAM server is configured for **this network**.
 *
 * Compares the server's `network_s0_hash` against S0 derived from chain
 * parameters alone -- domain tag, pinned floor context size, seed blob digest,
 * seeding flag. Nothing in the local derivation is read from the server, which
 * is what makes it an identity rather than an echo: a server configured for
 * another network cannot produce a matching value whatever it reports about
 * itself.
 *
 * Independent of the trunk's position, so it stays valid after commits and
 * throughout normal operation. It is checked once, at startup, before anything
 * else touches the server; a mismatch is fatal and never retried, because the
 * answer will not change until an operator edits a config file.
 *
 * Returns true when this network pins no CTAM identity
 * (`ctam_resize_seed_blob_sha256` empty) -- there is nothing to compare against.
 *
 * See doc/ctam/api/03-admin.md, "Network identity handshake".
 */
bool CheckCtamNetworkIdentity(const CtamRestClient::StatusResult& status, const Consensus::Params& params);

//! Human-readable diagnosis of a CheckCtamNetworkIdentity() failure: both hex
//! values plus the four preimage inputs, since the operator's next step is to
//! fix a config file and the single hash comparison cannot say which input
//! differs on its own.
std::string CtamNetworkIdentityMismatchMessage(const CtamRestClient::StatusResult& status,
                                               const Consensus::Params& params);

//! Commit genesis onto a trunk sitting at the initial trunk state S0.
//!
//! Genesis is an ordinary block: its work runs on a trunk overlay over S0 and
//! that overlay is committed at `(0, hashGenesisBlock)`. The digest genesis
//! produces *is* its id, so this also proves the CTAM server derives this
//! network's genesis from its own S0 -- the commit and the self-check are one
//! call. See spec/08-genesis-and-height-zero.md §7.
//!
//! The header comes from chainparams rather than the block index, so this can
//! run before the index has genesis in it (a rebuild does exactly that).
//! Throws std::runtime_error if the trunk is not at S0 or the digest differs.
void CommitCtamGenesis(CtamRestClient& client, const CChainParams& chainparams);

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

//! A chain-rebuild session for a block import (`-reindex`, `-loadblock`),
//! together with the trunk ownership it needs. See CtamChainRebuild
//! (crypto/ctam_client.h) for the procedure itself; this is where it is
//! anchored to the node's block tree and to the node's trunk mutex.
//!
//! The session's base is the block CTAM's trunk currently sits on. When that
//! block is not in this node's index, the trunk describes a chain the node no
//! longer has -- which is exactly what `-reindex` leaves behind, having just
//! discarded the index the trunk was derived from -- so the trunk is durably
//! reset to the zero state and the session starts from BNG genesis. That is
//! the "cloned from height zero" base, and discarding a derived cache the node
//! can no longer interpret is what EnsureCtamAlignedTo would do anyway.
//!
//! The session is absent (`operator bool` false) when there is no CTAM
//! backend, or when the trunk could not be brought to a usable base. The
//! caller then falls back to ordinary per-header verification, which is what
//! the import did before it became a coordinated CTAM operation.
//!
//! Construct without cs_main held. The trunk mutex is held for the object's
//! whole lifetime; CtamNodeSync's tip-movement hooks additionally stand down
//! for the duration of the import.
class CtamChainRebuildSession
{
public:
    explicit CtamChainRebuildSession(ChainstateManager& chainman) LOCKS_EXCLUDED(cs_main);
    ~CtamChainRebuildSession();

    CtamChainRebuildSession(const CtamChainRebuildSession&) = delete;
    CtamChainRebuildSession& operator=(const CtamChainRebuildSession&) = delete;

    explicit operator bool() const { return m_rebuild != nullptr; }
    CtamChainRebuild* operator->() const { return m_rebuild.get(); }
    CtamChainRebuild* get() const { return m_rebuild.get(); }

    //! Give up on the session after a daemon failure. The trunk keeps whatever
    //! prefix was already committed, which ordinary reconciliation replays
    //! forward; the caller stops asking for derived ids.
    void Abandon() noexcept;

private:
    std::string m_endpoint;
    std::unique_ptr<CtamChainRebuild> m_rebuild;
    bool m_locked{false};
};

//! Bring the CTAM trunk to rest on the active tip once a block import is over.
//! The importer owns the trunk while ImportBlocks runs, so this is where
//! ordinary steady-state alignment resumes. A failure here is fatal for the
//! same reason the startup reconcile is: a node whose derived CTAM state does
//! not describe its own chain cannot verify a header.
void FinishCtamChainImport(ChainstateManager& chainman) LOCKS_EXCLUDED(cs_main);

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
    //! True while a block import owns the trunk. See the definition.
    bool ImporterOwnsTrunk() const;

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
