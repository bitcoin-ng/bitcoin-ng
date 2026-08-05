// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_CRYPTO_CTAM_CLIENT_H
#define BITCOIN_CRYPTO_CTAM_CLIENT_H

#include <crypto/ctam_trunk_identity.h>
#include <span.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

class UniValue;

struct CTAMClientOptions {
    std::string base_url;
    int timeout_ms;
};

struct CTAMDifficultyTriple {
    static constexpr uint32_t MIN_MAJOR_CONTEXT_SIZE{27};
    //! Daemon resize ceiling: /admin/context-size rejects context_size >= 64.
    //! The consensus-level maximum is still an open GIP-0003 question; this
    //! only mirrors what the daemon can physically build.
    static constexpr uint32_t MAX_MAJOR_CONTEXT_SIZE{63};
    static constexpr uint32_t DEFAULT_MAJOR_CONTEXT_SIZE{MIN_MAJOR_CONTEXT_SIZE};
    static constexpr uint8_t CONSENSUS_MINOR_ROUNDS{16};
    static constexpr uint8_t MAX_MINOR_ROUNDS{64};

    unsigned int energy_difficulty;
    uint32_t major_ctam_difficulty_context_size{DEFAULT_MAJOR_CONTEXT_SIZE};
    uint8_t minor_ctam_difficulty_rounds{CONSENSUS_MINOR_ROUNDS};
};

//! The floor reached from the difficulty side and the floor that goes into S0
//! are the same number. They are declared apart because they are different
//! concepts -- one bounds a retarget, the other pins a preimage -- so bind them
//! here rather than leaving a silent coincidence: a drift must be a compile
//! error, not a handshake that fails against every correctly configured server.
static_assert(CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE == CTAM_S0_FLOOR_CONTEXT_SIZE,
              "the S0 preimage must be pinned at the protocol floor context size");

class CtamRestError : public std::runtime_error
{
public:
    CtamRestError(std::string message, int error);
    CtamRestError(std::string message, int http_status, std::string problem_code);

    int ErrorCode() const { return m_error; }
    int HttpStatus() const { return m_http_status; }
    const std::string& ProblemCode() const { return m_problem_code; }
    bool IsTimeout() const;
    bool IsProblem(std::string_view code) const { return m_problem_code == code; }

private:
    int m_error{-1};
    int m_http_status{0};
    std::string m_problem_code;
};

class CtamRestClient
{
public:
    static constexpr std::size_t OUTPUT_SIZE{32};

    struct MineResult {
        bool found;
        std::optional<std::array<unsigned char, OUTPUT_SIZE>> digest;
        uint64_t branch_key;
        bool branch_kept;
        std::optional<uint32_t> winning_nonce;
        uint32_t nonce_start;
        uint32_t nonce_end;
        uint32_t nonce_offset;
        uint64_t attempts;
        unsigned int energy_difficulty;
        uint32_t major_ctam_difficulty_context_size;
        uint8_t minor_ctam_difficulty_rounds;
    };

    struct MiningJob {
        std::string job_id;
        std::string status;
        bool found;
        std::optional<std::array<unsigned char, OUTPUT_SIZE>> digest;
        std::optional<uint32_t> winning_nonce;
        uint64_t attempts;
        uint32_t nonce_start;
        uint32_t nonce_end;
        uint32_t nonce_offset;
        uint64_t branch_key;
        bool branch_kept;
        unsigned int energy_difficulty;
        uint32_t major_ctam_difficulty_context_size;
        uint8_t minor_ctam_difficulty_rounds;
        uint32_t injection_rounds_difficulty;
        uint32_t rounds;
        std::optional<std::string> error;

        bool IsTerminal() const;
    };

    struct StatusResult {
        std::string ctam_version;
        std::string status;
        uint32_t context_size;
        uint32_t backing_context_size;
        uint32_t required_backing_context_size;
        //! Where the trunk is: a reset origin, then one chained link per commit.
        //! Compare against `network_s0_hash` to test for the initial state;
        //! cache and compare across calls to detect a trunk that moved. Never
        //! derive one, and never use it to identify the network.
        CtamTrunkHash trunk_hash;
        //! Which network this server is configured for: S0, a per-network
        //! constant that no chain activity moves. Required, not optional -- a
        //! server that omits it is a pre-handshake server, which is an answer,
        //! and the wrong one. Compare against ComputeCtamS0() from chain
        //! parameters; never adopt it.
        CtamTrunkHash network_s0_hash;
        std::optional<uint64_t> bng_height;
        std::optional<std::string> bng_block_hash;
        uint64_t branch_count;
        uint64_t rewind_depth;
        uint64_t rewind_usable_depth;
        //! Checkpoint a full-depth rewind would land on. Null for two different
        //! reasons, and rewind_can_reach_s0 is what tells them apart: either
        //! there is no usable history at all, or the journal runs all the way
        //! down and the landing state is S0, which no height/hash names.
        std::optional<uint64_t> rewind_oldest_height;
        std::optional<std::string> rewind_oldest_block_hash;
        std::optional<uint32_t> rewind_oldest_context_size;
        //! True when the journal bottoms out at S0. Its last operand undoes
        //! genesis, so every committed block is reachable, genesis included.
        bool rewind_can_reach_s0;
        uint64_t pending_context_resizes;
        uint32_t min_context_size;
        std::string resize_mode;
        std::string resize_seed_blob_sha256;
        //! Whether a fresh trunk is filled from the seed blob rather than
        //! zeroed (`always_preseed_random_state` on the server). An S0 input,
        //! so two nodes differing only in this flag hold materially different
        //! trunks. Reported for diagnostics: it tells an operator *which* of the
        //! four inputs a `network_s0_hash` mismatch is about.
        bool seed_empty_trunk;
        uint64_t resize_seed_blob_size_bytes;
        std::optional<uint64_t> persisted_height;
        std::optional<std::string> persisted_block_hash;
        bool state_in_sync;
    };

    struct CtaSha256Result {
        std::array<unsigned char, OUTPUT_SIZE> digest;
        uint64_t branch_key;
        bool branch_kept;
        uint32_t injection_rounds_difficulty;
        uint32_t rounds;
    };

    struct CommitBranchResult {
        std::string status;
    };

    struct ResetResult {
        std::string status;
        uint32_t context_size;
        //! Always S0 for `context_size` -- a reset is what produces it.
        CtamTrunkHash trunk_hash;
        std::optional<uint64_t> bng_height;
        std::optional<std::string> bng_block_hash;
        uint64_t branch_count;
        bool persisted;
        bool state_in_sync;
    };

    struct ResizeContextResult {
        uint32_t old_context_size;
        uint32_t new_context_size;
        uint32_t old_backing_context_size;
        uint32_t new_backing_context_size;
    };

    struct RewindBranchResult {
        std::string status;
        uint64_t branch_key;
        uint64_t tip_height;
        std::string tip_block_hash;
        uint64_t back_to_height;
        std::string back_to_block_hash;
        uint64_t num_of_commits;
        uint64_t overlay_entries;
        uint64_t ctx_seed;
        uint32_t context_size;
        uint64_t rewind_depth;
    };

    struct BranchInfo {
        uint64_t key;
        std::optional<std::string> name;
        //! The trunk identity this branch was forked from. Equal to the live
        //! `trunk_hash` iff the branch is still valid against it -- which is
        //! what `orphan` reports, and a sound check on its own.
        CtamTrunkHash parent_trunk_hash;
        uint32_t context_size;
        bool orphan;
        uint64_t cxor_count;
        uint64_t overlay_entries;
        std::optional<uint64_t> last_ctx_seed;
        bool rewound;
    };

    struct DeleteBranchResult {
        std::string status;
        uint64_t branch_key;
    };

    struct DeleteBranchesResult {
        std::string status;
        uint64_t deleted;
    };

    struct SaveStateResult {
        std::string status;
        uint64_t generation;
        uint32_t context_size;
        CtamTrunkHash trunk_hash;
        std::optional<uint64_t> checkpoint_height;
        std::optional<std::string> checkpoint_block_hash;
        uint64_t bytes_written;
        bool fsync;
    };

    struct StateInfoResult {
        bool present;
        std::string state_path;
        std::optional<uint64_t> format_version;
        std::optional<uint64_t> generation;
        std::optional<uint32_t> context_size;
        std::optional<CtamTrunkHash> trunk_hash;
        std::optional<uint64_t> checkpoint_height;
        std::optional<std::string> checkpoint_block_hash;
        std::optional<uint64_t> branch_count;
        std::optional<uint64_t> rewind_depth;
        uint64_t bytes_on_disk;
        std::optional<uint64_t> modified_unix;
        bool in_sync;
        std::optional<std::string> last_save_error;
    };

    struct LoadStateResult {
        std::string status;
        std::string source_path;
        uint32_t old_context_size;
        uint32_t new_context_size;
        bool context_size_changed;
        std::optional<uint64_t> old_height;
        std::optional<uint64_t> new_height;
        std::optional<std::string> old_block_hash;
        std::optional<std::string> new_block_hash;
        CtamTrunkHash trunk_hash;
        uint64_t branch_count;
        uint64_t rewind_depth;
        uint64_t generation;
    };

    //! One header to replay-and-commit as part of a ReplayAndCommitRun. The
    //! caller owns work_bytes' backing storage (e.g. a CtamHeaderMiningWork)
    //! for the duration of the call.
    struct CtamReplayStep {
        std::span<const unsigned char> work_bytes;
        CTAMDifficultyTriple difficulty;
        uint64_t bng_height;
        std::string bng_block_hash;
        //! The caller owns chain-specific epoch detection. A marked step must
        //! begin a fresh replay segment even when its context size was carried
        //! forward unchanged across the boundary.
        bool starts_new_epoch{false};
    };

    //! Per-step hook for ReplayAndCommitRun. See that member's declaration.
    using ReplayStepObserver =
        std::function<void(const CtamReplayStep&, const std::array<unsigned char, OUTPUT_SIZE>&)>;

    //! One retained fast-forward operand spans at most this many BNG blocks,
    //! while the final segment-sized tail stays per-block. The CTAM server's
    //! journal defaults to 288 operands, so a bulk prefix at this segment size
    //! reaches far past any window a caller plans against. Never
    //! infer the reachable depth from this constant and the configured journal
    //! depth: plan against rewind_usable_depth from /status, which
    //! max_backing_drift_bits can hold below the configured value.
    static constexpr size_t MAX_REPLAY_SEGMENT_BLOCKS{16};

    explicit CtamRestClient(const CTAMClientOptions& options);
    ~CtamRestClient();

    UniValue Health() const;
    StatusResult Status() const;
    std::array<unsigned char, OUTPUT_SIZE> CTA_SHA256(std::span<const unsigned char> message, const CTAMDifficultyTriple& difficulty, bool keep_branch = false) const;
    CtaSha256Result PostCtaSha256Message(std::span<const unsigned char> input, const CTAMDifficultyTriple& difficulty,
                                        bool keep_branch = false, std::optional<uint64_t> clone_from = std::nullopt,
                                        std::optional<uint64_t> expected_trunk_height = std::nullopt,
                                        std::optional<std::string_view> expected_trunk_block_hash = std::nullopt) const;
    CtaSha256Result PostCtaSha256MessageKeepBranch(std::span<const unsigned char> message, const CTAMDifficultyTriple& difficulty) const;
    uint64_t CreateBranch(std::optional<uint64_t> expected_trunk_height = std::nullopt,
                          std::optional<std::string_view> expected_trunk_block_hash = std::nullopt) const;
    std::vector<BranchInfo> ListBranches() const;
    BranchInfo GetBranch(uint64_t branch_key) const;
    uint64_t CloneBranch(uint64_t branch_key, std::optional<std::string_view> name = std::nullopt) const;
    DeleteBranchResult DeleteBranch(uint64_t branch_key) const;
    DeleteBranchesResult DeleteBranches() const;
    RewindBranchResult RewindBranch(uint64_t branch_key,
                                    uint64_t tip_height, std::string_view tip_block_hash, uint32_t tip_context_size,
                                    uint64_t back_to_height, std::string_view back_to_block_hash, uint32_t back_to_context_size,
                                    std::optional<uint64_t> num_of_commits = std::nullopt) const;
    CommitBranchResult CommitBranch(uint64_t branch_key) const;
    CommitBranchResult CommitBranch(uint64_t branch_key, uint64_t bng_height, std::string_view bng_block_hash) const;
    //! Reinitialize the daemon's trunk to an unlabelled zero state. CTAM 0.5
    //! forbids attaching BNG checkpoint metadata to a freshly seeded trunk.
    //! persist=true durably checkpoints the reset before a reset-and-replay.
    ResetResult AdminReset(uint32_t context_size, bool persist = false) const;
    //! POST /admin/context-size: non-destructive synchronous-blocking resize of
    //! the live context (trunk key, BNG checkpoint and branches survive).
    ResizeContextResult AdminResizeContext(uint32_t context_size) const;
    //! Resize the daemon to context_size if its live context differs, then
    //! return a fresh status. The daemon demands the request's
    //! context_size_difficulty exactly equal its live context, so callers must
    //! reconcile before solving or replaying a header.
    StatusResult EnsureContextSize(uint32_t context_size) const;
    RewindBranchResult Rewind(uint64_t tip_height, std::string_view tip_block_hash, uint32_t tip_context_size,
                              uint64_t back_to_height, std::string_view back_to_block_hash, uint32_t back_to_context_size,
                              std::optional<uint64_t> num_of_commits = std::nullopt) const;
    StateInfoResult AdminState() const;
    SaveStateResult AdminSaveState(bool fsync = true) const;
    LoadStateResult AdminLoadState(std::optional<std::string_view> path = std::nullopt,
                                   std::optional<uint64_t> expected_checkpoint_height = std::nullopt,
                                   std::optional<std::string_view> expected_checkpoint_block_hash = std::nullopt,
                                   bool force = false) const;
    //! Replay and checkpoint-commit an oldest-first run of headers onto the
    //! trunk. Catch-up work is chained with clone_from and committed in
    //! context-homogeneous segments of at most MAX_REPLAY_SEGMENT_BLOCKS; the
    //! final MAX_REPLAY_SEGMENT_BLOCKS blocks remain one commit each so normal
    //! near-tip rewinds retain block granularity. Every caller-marked epoch
    //! boundary and context transition ends a segment; a transition is
    //! applied to the live trunk and consumed by the following checkpointed
    //! commit.
    //! Returns the trunk status after the last step, or the current status,
    //! unchanged, for an empty run.
    //!
    //! `observe_step`, when set, sees every step together with the CTA-SHA256
    //! digest CTAM produced for it, before that step's segment is committed.
    //! Throwing from it aborts the run; the in-flight branch is released first.
    //! Ordinary reconciliation passes nothing here and discards the digests --
    //! it is rebuilding a derived cache from headers that were already checked.
    //! The full-chain integrity replay passes an observer that re-proves each
    //! header against its own period requirement as the trunk is rebuilt.
    StatusResult ReplayAndCommitRun(std::span<const CtamReplayStep> run,
                                    const ReplayStepObserver& observe_step = {}) const;
    StatusResult EnsureReadyForMining(const CTAMDifficultyTriple& difficulty) const;
    MiningJob StartMiningJob(std::span<const unsigned char> work_bytes,
                             uint32_t nonce_offset,
                             uint32_t nonce_start,
                             uint32_t nonce_end,
                             const CTAMDifficultyTriple& difficulty,
                             std::span<const unsigned char> initial_state = {},
                             bool keep_branch = false) const;
    MiningJob GetMiningJob(std::string_view job_id) const;
    MiningJob StopMiningJob(std::string_view job_id) const;
    MineResult MineCSHA256(std::span<const unsigned char> work_bytes,
                           uint32_t nonce_offset,
                           uint32_t nonce_start,
                           uint32_t nonce_end,
                           const CTAMDifficultyTriple& difficulty,
                           std::span<const unsigned char> initial_state = {},
                           bool keep_branch = false) const;

private:
    //! Reusable libevent transport state (event base + persistent HTTP/1.1
    //! connection). Created lazily, discarded whenever connection reuse would
    //! be unsafe, and recreated on the next request.
    struct Transport;

    UniValue RequestJSON(int method, std::string_view path, std::string_view body = {}) const;
    //! Perform one request attempt on the persistent transport. Requires
    //! m_transport_mutex to be held by the caller.
    UniValue RequestOnce(int method, const std::string& target, std::string_view body) const;
    Transport& EnsureTransport() const;
    void ResetTransport() const;

    std::string m_host;
    uint16_t m_port;
    std::string m_target_prefix;
    int m_timeout_ms;
    //! Serializes requests: one HTTP/1.1 connection must not carry
    //! interleaved requests from concurrent callers.
    mutable std::mutex m_transport_mutex;
    mutable std::unique_ptr<Transport> m_transport;
};

/**
 * True iff the CTAM server reports a trunk that has committed nothing since its
 * last reset.
 *
 * `trunk_hash == network_s0_hash`, read straight off one response with nothing
 * recomputed. It is not circular: `trunk_hash` is
 * *recorded state* that chains on every commit, while `network_s0_hash` is a
 * constant the server derives from its configuration, so the two agree only
 * where a reset left the trunk. (A reset explicitly requested at a size other
 * than the floor lands on a different origin and reads as "moved"; that mode is
 * a testing affordance, not something production drives.)
 *
 * It deliberately says nothing about **height** -- S0 has none -- and nothing
 * about **history**: a reset reproduces the value, so this answers "nothing
 * committed since the last reset", never "nothing ever committed".
 *
 * It also says nothing about whether the server is configured for *this
 * network*: both sides of the comparison come from the server's own answer, so
 * a server on a foreign network is entirely self-consistent here. That question
 * is node::CheckCtamNetworkIdentity(), answered once at startup.
 */
bool CtamStatusIsAtInitialState(const CtamRestClient::StatusResult& status);

//! Rebuild a chain's identity from block bytes: derive each block's id by
//! advancing one CTAM overlay branch, oldest-first, and commit that branch onto
//! the trunk at the cadence CtamRestClient::ReplayAndCommitRun uses.
//!
//! **Why this is not ReplayAndCommitRun.** CtamReplayStep takes
//! `bng_block_hash` as an *input*. Every fast-forward caller has one, because
//! it comes off an existing CBlockIndex. An import has no block index yet: the
//! id is the digest the step is about to produce. A procedure that takes the id
//! as an input cannot serve a path where the id is the output.
//!
//! **Why it is a session and not a run.** The order the blocks must be replayed
//! in is only knowable one block at a time. A block's successor is the record
//! whose hashPrevBlock is that block's id -- and that id is exactly what the
//! step produces. The caller therefore drives, and owns the ordering:
//!
//!     const auto digest{session.Advance(step, parent_hash)};
//!     ...check the proof, accept the block under uint256{*digest}...
//!     session.Accept(id);   // adopt it; commits the segment on cadence
//!     session.Discard();    // or drop it; the session's tip does not move
//!     ...
//!     session.Finish();     // commit whatever is still in flight
//!
//! Advance() deliberately does not consume the step. The branch it produced is
//! held aside until Accept(), so a block the caller rejects leaves the tip
//! exactly where it was and the run carries on with a different block.
//!
//! **Ownership.** Not thread safe, and every call may mutate CTAM branch state
//! or commit to the trunk, so the caller must own the trunk for the session's
//! whole lifetime (node::GetCtamTrunkMutex(), plus whatever rule keeps the
//! steady-state tip-movement hooks from mutating it concurrently).
//!
//! **Cadence.** A segment is at most MAX_REPLAY_SEGMENT_BLOCKS blocks and is
//! context-homogeneous; a caller-marked epoch boundary or a context-size change
//! ends one. Unlike ReplayAndCommitRun this cannot keep the final segment-sized
//! tail at one commit per block, because a session never knows which block is
//! its last. The last commit therefore spans up to a full segment, which is the
//! same shape EnsureCtamAlignedTo already walks back through when a rewind
//! target lands inside a fast-forward segment.
class CtamChainRebuild
{
public:
    //! One block to rebuild. CtamRestClient::CtamReplayStep minus
    //! bng_block_hash -- see the class comment for why that field cannot exist
    //! here. The caller owns work_bytes' backing storage across Advance().
    struct Step {
        std::span<const unsigned char> work_bytes;
        CTAMDifficultyTriple difficulty;
        uint64_t bng_height;
        //! As in CtamReplayStep: a marked step must begin a fresh segment even
        //! when its context size was carried forward unchanged.
        bool starts_new_epoch{false};
    };

    //! Start a session whose tip is the block at (base_height, base_hash).
    //! Verifies that CTAM's trunk actually sits there -- at base_height 0 that
    //! means the zero state, whose trunk carries no BNG metadata at all, so
    //! base_hash is the caller's genesis id and is never compared to CTAM.
    //! Throws if the trunk is somewhere else.
    CtamChainRebuild(const CtamRestClient& client, uint64_t base_height, std::string base_hash);
    ~CtamChainRebuild();

    CtamChainRebuild(const CtamChainRebuild&) = delete;
    CtamChainRebuild& operator=(const CtamChainRebuild&) = delete;

    //! Hash `step` against the advancing branch and hand out its digest,
    //! without adopting it. Returns nullopt when `parent_hash` is not this
    //! session's tip: the block belongs to a fork the linear branch is not on,
    //! and the caller must fall back to the ordinary per-header path for it.
    //! Throws on daemon failure, after which the session is unusable.
    std::optional<std::array<unsigned char, CtamRestClient::OUTPUT_SIZE>>
    Advance(const Step& step, const std::string& parent_hash);

    //! Adopt the block Advance() just produced, under the id the caller
    //! derived from its digest. Commits the segment when the cadence says so.
    void Accept(const std::string& block_hash);

    //! Drop the block Advance() just produced. The tip does not move.
    void Discard() noexcept;

    //! Commit the in-flight segment and end the session. Idempotent.
    CtamRestClient::StatusResult Finish();

    uint64_t TipHeight() const { return m_tip_height; }
    const std::string& TipHash() const { return m_tip_hash; }
    //! Blocks adopted, and trunk commits spent adopting them. The first is
    //! what a rebuild is worth; the second is what it cost.
    uint64_t BlocksAdvanced() const { return m_advanced; }
    uint64_t Commits() const { return m_commits; }

private:
    void CommitSegment();
    void ReleaseBranches() noexcept;

    const CtamRestClient& m_client;
    uint64_t m_tip_height;
    std::string m_tip_hash;
    uint32_t m_live_context_size{0};
    //! The advancing branch, and the branch Advance() produced but Accept()
    //! has not adopted. Zero means "none": CTAM never hands out branch key 0.
    uint64_t m_branch_key{0};
    uint64_t m_pending_branch{0};
    uint64_t m_pending_height{0};
    //! Blocks adopted onto m_branch_key since the last commit.
    size_t m_segment_len{0};
    uint64_t m_advanced{0};
    uint64_t m_commits{0};
    bool m_finished{false};
};

//! Return the process-local client for one CTAM endpoint. A BNG process has
//! one daemon per node, and all validation, mining, and synchronization paths
//! for that endpoint must share its persistent transport and request ordering.
std::shared_ptr<CtamRestClient> GetSharedCtamRestClient(const CTAMClientOptions& options);

#endif // BITCOIN_CRYPTO_CTAM_CLIENT_H
