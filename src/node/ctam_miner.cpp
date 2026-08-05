// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <node/ctam_miner.h>
#include <chainparams.h>
#include <consensus/params.h>
#include <crypto/ctam_trunk_identity.h>

#include <arith_uint256.h>
#include <chain.h>
#include <common/args.h>
#include <logging.h>
#include <node/ctam_sync.h>
#include <util/signalinterrupt.h>
#include <util/strencodings.h>
#include <validation.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <vector>

namespace node {
namespace {

//! This network's consensus parameters.
//!
//! Used only on the paths that do not already carry a `Consensus::Params&`.
//! What is read from it is the CTAM identity pin -- the seed blob digest and
//! the blob-vs-zeros fill -- which selects *which network's* initial trunk
//! state S0 is, so it is as much a chain parameter as the genesis hash.
const Consensus::Params& ConsensusParams()
{
    return ::Params().GetConsensus();
}

constexpr int DEFAULT_CTAM_TIMEOUT_MS{5000};
//! First poll delay after starting a mining job. Easy-difficulty jobs (tests)
//! finish in a few milliseconds, so start polling almost immediately and back
//! off exponentially towards CTAM_MINING_POLL_INTERVAL for longer jobs.
constexpr auto CTAM_MINING_INITIAL_POLL_INTERVAL{std::chrono::milliseconds{1}};
constexpr auto CTAM_MINING_POLL_INTERVAL{std::chrono::milliseconds{50}};
constexpr auto CTAM_MINING_CANCELLATION_TIMEOUT{std::chrono::seconds{30}};

void RequireCtamTrunkState(const CtamRestClient::StatusResult& status, int expected_height, const uint256& expected_hash, uint32_t expected_context_size, const Consensus::Params& params)
{
    if (status.status != "running") {
        throw std::runtime_error("CTAM status is not running");
    }
    if (status.context_size != expected_context_size) {
        throw std::runtime_error(strprintf("CTAM context_size %u does not match expected context_size %u", status.context_size, expected_context_size));
    }
    if (expected_height < 0) {
        throw std::runtime_error("CTAM trunk state requires a non-negative BNG height");
    }
    // The `expected_height == 0` half encodes the genesis-is-uncommitted
    // convention and is spec/08-genesis-and-height-zero.md §7's to remove, not
    // this change's. IsCtamInitialState() replaces only the identity half.
    if (expected_height == 0 && IsCtamInitialState(status, params)) {
        return;
    }
    if (!status.bng_height) {
        throw std::runtime_error("CTAM status is missing bng_height; cannot prove trunk state matches BNG chain prefix");
    }
    if (*status.bng_height != static_cast<uint64_t>(expected_height)) {
        throw std::runtime_error(strprintf("CTAM trunk height %u does not match expected BNG height %d", *status.bng_height, expected_height));
    }
    if (!status.bng_block_hash) {
        throw std::runtime_error("CTAM status is missing bng_block_hash; cannot prove trunk state matches BNG chain prefix");
    }
    if (*status.bng_block_hash != expected_hash.ToString()) {
        throw std::runtime_error("CTAM trunk block hash does not match expected BNG chain prefix");
    }
}

struct RetainedVerificationBranch {
    uint64_t branch_key;
    //! The trunk identity this lineage was built against. Since CTAM-0008 this
    //! is a complete generation check on its own: it chains on every commit and
    //! never repeats. It replaced a three-term match on (trunk_key, height,
    //! hash) that existed only because no single term was an identity.
    CtamTrunkHash trunk_hash;
    uint32_t context_size;
};

class VerificationStateError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

bool IsBranchStateProblem(const CtamRestError& error)
{
    return error.IsProblem("context-size-mismatch") ||
           error.IsProblem("rewind-history-unavailable") ||
           error.IsProblem("rewind-history-mismatch") ||
           error.IsProblem("rewind-provenance-invalid") ||
           error.IsProblem("reorg-metadata-required");
}

std::mutex g_verification_branches_mutex;
std::map<std::pair<std::string, std::string>, RetainedVerificationBranch> g_verification_branches;

std::atomic<uint64_t> g_ctam_tip_generation{0};
std::mutex g_active_mining_mutex;
std::condition_variable g_active_mining_cv;
bool g_active_mining{false};

class ActiveMiningGuard
{
public:
    ActiveMiningGuard()
    {
        std::lock_guard lock{g_active_mining_mutex};
        if (g_active_mining) throw std::runtime_error("BNG attempted to start a second CTAM mining job");
        g_active_mining = true;
    }

    ~ActiveMiningGuard()
    {
        {
            std::lock_guard lock{g_active_mining_mutex};
            g_active_mining = false;
        }
        g_active_mining_cv.notify_all();
    }
};

} // namespace

bool DigestMeetsTarget(const std::array<unsigned char, CtamRestClient::OUTPUT_SIZE>& digest, unsigned int bits)
{
    arith_uint256 target;
    bool negative{false};
    bool overflow{false};
    target.SetCompact(bits, &negative, &overflow);
    if (negative || overflow || target == 0) {
        // Unreachable while ContextualCheckBlockHeader binds nBits to the
        // expected schedule before any CTAM call: a malformed target here means
        // BNG's own difficulty state is wrong, not that a peer misbehaved.
        throw std::runtime_error("CTAM energy difficulty encodes an invalid target");
    }
    return UintToArith256(uint256{digest}) <= target;
}

void NotifyCtamTipChanged()
{
    g_ctam_tip_generation.fetch_add(1, std::memory_order_release);
}

bool WaitForCtamMiningCancellation()
{
    std::unique_lock lock{g_active_mining_mutex};
    return g_active_mining_cv.wait_for(lock, CTAM_MINING_CANCELLATION_TIMEOUT, [] { return !g_active_mining; });
}

void InvalidateCtamVerificationBranches(std::string_view endpoint)
{
    std::lock_guard lock{g_verification_branches_mutex};
    for (auto it{g_verification_branches.begin()}; it != g_verification_branches.end();) {
        if (it->first.first == endpoint) {
            it = g_verification_branches.erase(it);
        } else {
            ++it;
        }
    }
}

bool CtamTrunkMatchesBlock(const CtamRestClient::StatusResult& status, int height, const uint256& hash, uint32_t expected_context_size)
{
    if (status.status != "running" || status.context_size != expected_context_size || height < 0) {
        return false;
    }
    return status.bng_height && *status.bng_height == static_cast<uint64_t>(height) &&
           status.bng_block_hash && *status.bng_block_hash == hash.ToString();
}

Mutex& GetCtamTrunkMutex()
{
    static Mutex g_ctam_trunk_mutex;
    return g_ctam_trunk_mutex;
}

Mutex& GetCtamVerificationGenerationMutex()
{
    static Mutex g_ctam_verification_generation_mutex;
    return g_ctam_verification_generation_mutex;
}

CtamMiningOptions GetCtamMiningOptions(const ArgsManager& args)
{
    return {
        .client_options = {
            .base_url = args.GetArg("-ctamresturl", "http://127.0.0.1:8080/"),
            .timeout_ms = static_cast<int>(args.GetIntArg("-ctamtimeoutms", DEFAULT_CTAM_TIMEOUT_MS)),
        },
    };
}

CTAMDifficultyTriple BuildCtamDifficulty(const CBlockHeader& header)
{
    return {
        .energy_difficulty = header.nBits,
        .major_ctam_difficulty_context_size = header.nMajorWorkCtxSize,
        .minor_ctam_difficulty_rounds = header.nMinorWorkRounds,
    };
}

CTAMDifficultyTriple BuildCtamDifficulty(const WorkRequirements& expected)
{
    return {
        .energy_difficulty = expected.nBits,
        .major_ctam_difficulty_context_size = expected.nMajorWorkCtxSize,
        .minor_ctam_difficulty_rounds = expected.nMinorWorkRounds,
    };
}

CtamMiningBackend::CtamMiningBackend(const ArgsManager& args)
    : m_options{GetCtamMiningOptions(args)},
      m_client{GetSharedCtamRestClient(m_options.client_options)},
      m_endpoint{m_options.client_options.base_url}
{
}

uint32_t CtamMiningBackend::GetLiveContextSize() const
{
    return m_client->Status().context_size;
}

CTAMDifficultyTriple CtamMiningBackend::BuildDifficulty(const CBlockHeader& header) const
{
    return BuildCtamDifficulty(header);
}

CtamHeaderMiningWork CtamMiningBackend::BuildHeaderWork(const CBlockHeader& header) const
{
    return BuildCtamHeaderMiningWork(header);
}

uint256 CtamMiningBackend::GetGenesisPowHash(const CBlockHeader& genesis) const
{
    if (!genesis.hashPrevBlock.IsNull() || genesis.nHeight != 0) {
        throw std::invalid_argument("CTAM genesis self-check requires the genesis header");
    }
    LOCK(GetCtamTrunkMutex());

    CtamRestClient& client{*m_client};
    const auto original{client.Status()};
    if (original.status != "running") {
        throw std::runtime_error("CTAM status is not running during the genesis self-check");
    }

    const CTAMDifficultyTriple difficulty{BuildCtamDifficulty(genesis)};
    // The context size is an S0 input, so IsCtamInitialState() subsumes the
    // separate size check this used to carry alongside it.
    const bool canonical_zero{
        IsCtamInitialState(original, ConsensusParams()) &&
        original.context_size == difficulty.major_ctam_difficulty_context_size};
    std::optional<CtamRestClient::SaveStateResult> saved;

    const auto restore = [&] {
        if (!saved) return;
        std::optional<std::string_view> checkpoint_hash;
        if (saved->checkpoint_block_hash) checkpoint_hash.emplace(*saved->checkpoint_block_hash);
        const auto loaded{client.AdminLoadState(
            std::nullopt, saved->checkpoint_height, checkpoint_hash, /*force=*/true)};
        if (loaded.status != "loaded" ||
            loaded.new_context_size != original.context_size ||
            loaded.new_height != original.bng_height ||
            loaded.new_block_hash != original.bng_block_hash) {
            throw std::runtime_error("CTAM did not restore the pre-check trunk after deriving genesis");
        }
        const auto restored{client.Status()};
        if (restored.context_size != original.context_size ||
            restored.bng_height != original.bng_height ||
            restored.bng_block_hash != original.bng_block_hash ||
            !restored.state_in_sync) {
            throw std::runtime_error("CTAM restored state does not match the pre-check trunk");
        }
    };

    if (!canonical_zero) {
        saved = client.AdminSaveState(/*fsync=*/true);
        if (saved->status != "saved" || !saved->fsync ||
            saved->context_size != original.context_size ||
            saved->checkpoint_height != original.bng_height ||
            saved->checkpoint_block_hash != original.bng_block_hash) {
            throw std::runtime_error("CTAM could not checkpoint its trunk for the genesis self-check");
        }
        const auto reset{client.AdminReset(
            difficulty.major_ctam_difficulty_context_size, /*persist=*/false)};
        // A reset that does not land on S0 is now detectable rather than
        // assumed: trunk_hash is recorded state, so this compares the CTAM
        // server's own answer against the value this network expects.
        const auto& consensus{ConsensusParams()};
        const auto pinned_blob{CtamTrunkHashFromHex(consensus.ctam_resize_seed_blob_sha256)};
        if (!pinned_blob) {
            try {
                restore();
            } catch (const std::exception& restore_error) {
                throw std::runtime_error(strprintf(
                    "chainparams carries no valid CTAM resize seed blob digest, and the saved "
                    "trunk could not be restored: %s",
                    restore_error.what()));
            }
            throw std::runtime_error(
                "chainparams carries no valid CTAM resize seed blob digest, so this network's "
                "initial trunk state cannot be computed");
        }
        const CtamTrunkHash expected_s0{
            ComputeCtamS0(consensus.ctam_trunk_s0_tag,
                          difficulty.major_ctam_difficulty_context_size,
                          *pinned_blob,
                          consensus.ctam_seed_empty_trunk)};
        if (reset.status != "reset" || reset.trunk_hash != expected_s0 ||
            reset.context_size != difficulty.major_ctam_difficulty_context_size ||
            reset.bng_height || reset.bng_block_hash) {
            try {
                restore();
            } catch (const std::exception& restore_error) {
                throw std::runtime_error(strprintf(
                    "CTAM zero-state reset failed and its saved trunk could not be restored: %s",
                    restore_error.what()));
            }
            throw std::runtime_error("CTAM did not enter the required zero state for the genesis self-check");
        }
    }

    try {
        const auto work{BuildCtamHeaderMiningWork(genesis)};
        const auto result{client.PostCtaSha256Message(
            work.work_bytes, difficulty, /*keep_branch=*/false)};
        // `branch_kept` is the whole answer. CTAM still reports the key of the
        // ephemeral branch it hashed on, and that counter does not restart at
        // an AdminReset, so a non-zero key here says nothing about retention --
        // every other caller (and the mocks) treats {branch_key: N,
        // branch_kept: false} as a normal non-retaining reply.
        if (result.branch_kept) {
            throw std::runtime_error("CTAM genesis self-check unexpectedly retained a branch");
        }
        const uint256 pow_hash{result.digest};
        restore();
        InvalidateCtamVerificationBranches(m_endpoint);
        return pow_hash;
    } catch (const std::exception& check_error) {
        try {
            restore();
        } catch (const std::exception& restore_error) {
            InvalidateCtamVerificationBranches(m_endpoint);
            throw std::runtime_error(strprintf(
                "CTAM genesis self-check failed (%s), then restoring its saved trunk failed (%s)",
                check_error.what(), restore_error.what()));
        }
        InvalidateCtamVerificationBranches(m_endpoint);
        throw;
    }
}

bool CtamMiningBackend::SolveHeader(const util::SignalInterrupt& interrupt, CBlockHeader& header, uint64_t& max_tries, int expected_trunk_height, const uint256& expected_trunk_hash, uint256* pow_hash) const
{
    if (max_tries == 0 || interrupt) {
        return false;
    }
    if (header.nNonce == std::numeric_limits<uint32_t>::max()) {
        return true;
    }

    const uint64_t tip_generation{g_ctam_tip_generation.load(std::memory_order_acquire)};
    CtamRestClient& client{*m_client};
    const CTAMDifficultyTriple difficulty = BuildCtamDifficulty(header);
    {
        // The template/tip barrier must have set the new epoch size before
        // entering the mining call. Mining itself never resizes implicitly.
        LOCK(GetCtamTrunkMutex());
        const auto status = client.Status();
        RequireCtamTrunkState(status, expected_trunk_height, expected_trunk_hash, difficulty.major_ctam_difficulty_context_size, ConsensusParams());
    }
    if (g_ctam_tip_generation.load(std::memory_order_acquire) != tip_generation) return false;
    const CtamHeaderMiningWork work = BuildHeaderWork(header);

    const uint32_t nonce_start = header.nNonce;
    const uint64_t nonce_budget_end = uint64_t{nonce_start} + max_tries - 1;
    const uint32_t nonce_end = static_cast<uint32_t>(std::min<uint64_t>(std::numeric_limits<uint32_t>::max(), nonce_budget_end));

    const auto mining_start = std::chrono::steady_clock::now();
    LogDebug(BCLog::CTAM, "CTAM mining start: next_height=%d block_hash=%s nBits=%08x nonce_start=%u nonce_end=%u\n",
             expected_trunk_height + 1, GetHeaderPreimageId(header).ToString(), header.nBits, nonce_start, nonce_end);
    ActiveMiningGuard active_mining;
    CtamRestClient::MiningJob job = client.StartMiningJob(work.work_bytes, work.nonce_offset, nonce_start, nonce_end, difficulty, /*initial_state=*/{}, /*keep_branch=*/true);
    LogDebug(BCLog::CTAM, "CTAM mining job %s started for header_preimage=%s\n", job.job_id, GetHeaderPreimageId(header).ToString());
    auto poll_interval{CTAM_MINING_INITIAL_POLL_INTERVAL};
    while (!job.IsTerminal()) {
        if (interrupt || g_ctam_tip_generation.load(std::memory_order_acquire) != tip_generation) {
            job = client.StopMiningJob(job.job_id);
            const auto cancellation_deadline{
                std::chrono::steady_clock::now() + CTAM_MINING_CANCELLATION_TIMEOUT};
            while (!job.IsTerminal()) {
                if (std::chrono::steady_clock::now() >= cancellation_deadline) {
                    throw std::runtime_error("CTAM mining job did not stop before the cancellation deadline");
                }
                std::this_thread::sleep_for(CTAM_MINING_POLL_INTERVAL);
                job = client.GetMiningJob(job.job_id);
            }
            return false;
        }
        std::this_thread::sleep_for(poll_interval);
        poll_interval = std::min(poll_interval * 2, CTAM_MINING_POLL_INTERVAL);
        try {
            job = client.GetMiningJob(job.job_id);
        } catch (const CtamRestError& e) {
            if (!e.IsTimeout()) {
                throw;
            }
            LogWarning("CTAM GET /mining/%s timed out; job may still be running, polling that job_id again\n", job.job_id);
        }
    }

    const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - mining_start);
    LogDebug(BCLog::CTAM, "CTAM mining job %s finished polling: status=%s found=%d attempts=%u elapsed=%ds\n",
             job.job_id, job.status, job.found, job.attempts, elapsed.count());

    max_tries = job.attempts >= max_tries ? 0 : max_tries - job.attempts;

    if (job.status == "failed") {
        throw std::runtime_error(job.error.value_or("CTAM mining job failed"));
    }
    if (job.status == "stopped") {
        return false;
    }
    if (job.status != "completed") {
        throw std::runtime_error("CTAM mining job returned unexpected status: " + job.status);
    }
    if (!job.found) {
        return false;
    }
    if (!job.winning_nonce) {
        throw std::runtime_error("CTAM mining job completed without winning_nonce");
    }
    if (*job.winning_nonce < nonce_start || *job.winning_nonce > nonce_end) {
        throw std::runtime_error("CTAM mining job returned winning_nonce outside the requested range");
    }
    if (!job.digest) {
        throw std::runtime_error("CTAM mining job completed without digest metadata");
    }
    if (!job.branch_kept) {
        throw std::runtime_error("CTAM mining job found a nonce without retaining its winning branch");
    }
    if (job.branch_key == 0) {
        throw std::runtime_error("CTAM mining job returned an invalid winning branch key");
    }

    // The job-submission/poll loop above doesn't touch trunk state (the job
    // runs server-side attached to its own branch, independent of the trunk
    // until committed below), so only the recheck-through-commit tail needs
    // the shared trunk mutex -- taking it for the whole call would serialize
    // every tip-movement commit/rewind behind an in-progress mining job.
    std::unique_lock<Mutex> generation_lock{GetCtamVerificationGenerationMutex(), std::defer_lock};
    {
        LOCK(::cs_main);
        generation_lock.lock();
    }
    LOCK(GetCtamTrunkMutex());
    if (g_ctam_tip_generation.load(std::memory_order_acquire) != tip_generation) return false;
    const auto final_status = client.Status();
    RequireCtamTrunkState(final_status, expected_trunk_height, expected_trunk_hash, difficulty.major_ctam_difficulty_context_size, ConsensusParams());

    CBlockHeader solved_header{header};
    solved_header.nNonce = *job.winning_nonce;
    const CtamHeaderMiningWork solved_work = BuildHeaderWork(solved_header);
    const auto replay = client.PostCtaSha256Message(solved_work.work_bytes, difficulty, /*keep_branch=*/false);
    if (replay.branch_kept) {
        throw std::runtime_error("CTAM solved-header replay unexpectedly retained a branch");
    }
    if (*job.digest != replay.digest) {
        throw std::runtime_error("CTAM mining job digest does not match solved-header replay");
    }
    if (!DigestMeetsTarget(replay.digest, difficulty.energy_difficulty)) {
        throw std::runtime_error("CTAM mining job digest does not satisfy the requested target");
    }

    const uint256 solved_hash{replay.digest};
    const auto commit = client.CommitBranch(job.branch_key, static_cast<uint64_t>(expected_trunk_height + 1), solved_hash.ToString());
    if (commit.status != "committed") {
        throw std::runtime_error("CTAM winning branch commit failed with status: " + commit.status);
    }
    const auto committed_status{client.Status()};
    if (!committed_status.state_in_sync) {
        throw std::runtime_error("CTAM winning branch committed live state but persistence is out of sync");
    }
    if (committed_status.pending_context_resizes != 0) {
        throw std::runtime_error("CTAM winning branch commit did not consume the prepared context-size transition");
    }
    InvalidateCtamVerificationBranches(m_endpoint);
    header.nNonce = solved_header.nNonce;
    if (pow_hash) *pow_hash = solved_hash;
    return true;
}

bool CtamMiningBackend::SolveHeader(ChainstateManager& chainman, CBlockHeader& header, uint64_t& max_tries, uint256* pow_hash) const
{
    int expected_trunk_height{-1};
    uint256 expected_trunk_hash;
    const CBlockIndex* tip{nullptr};
    {
        LOCK(::cs_main);
        tip = chainman.ActiveChain().Tip();
        if (tip == nullptr) {
            throw std::runtime_error("Cannot mine with CTAM before BNG active chain has a tip");
        }
        expected_trunk_height = tip->nHeight;
        expected_trunk_hash = tip->GetBlockHash();
    }
    // The RPC/template producer barrier owns alignment and resize. Mining
    // never changes the live context implicitly; a stale template is simply
    // abandoned and rebuilt against the new tip.
    if (header.hashPrevBlock != expected_trunk_hash) return false;
    return SolveHeader(chainman.m_interrupt, header, max_tries, expected_trunk_height, expected_trunk_hash, pow_hash);
}

CtamPowHashResult CtamMiningBackend::GetPowHash(const CBlockHeader& header, const WorkRequirements& expected,
                                               const CtamParentAnchor& parent,
                                               const Consensus::Params& params) const
{
    for (int attempt{0}; attempt < 2; ++attempt) {
        CtamPowHashResult result{GetPowHashOnce(
            header, expected, params, parent.height, parent.hash,
            parent.context_size, parent.index, parent.active_tip)};
        if (result.status != CtamVerificationStatus::TRUNK_MOVED || attempt != 0) {
            return result;
        }

        // A branch generation changed between Status() and a paired CTAM
        // precondition. Discard every retained key for that generation and
        // rebuild exactly once from a fresh status. A second mismatch is
        // surfaced to validation as a transient local-state error.
        InvalidateCtamVerificationBranches(m_endpoint);
        LogDebug(BCLog::CTAM, "CTAM trunk moved while verifying header %s; rebuilding verification state once\n",
                 GetHeaderPreimageId(header).ToString());
    }
    throw std::logic_error("unreachable CTAM verification retry state");
}

CtamPowHashResult CtamMiningBackend::GetPowHashOnce(
    const CBlockHeader& header, const WorkRequirements& expected,
    const Consensus::Params& params,
    int expected_parent_height,
    const uint256& expected_parent_hash,
    uint32_t expected_parent_context_size,
    const CBlockIndex* expected_parent_index,
    const CBlockIndex* active_tip_index) const
{
    // Header verification owns only disposable branches. It never resizes or
    // commits the live trunk, so it is safe under cs_main and does not take
    // GetCtamTrunkMutex(). POST /branches' paired precondition makes a
    // concurrent tip movement a typed, fail-closed tip-mismatch.
    LOCK(GetCtamVerificationGenerationMutex());
    CtamRestClient& client{*m_client};
    uint64_t disposable_base{0};
    uint64_t disposable_result{0};
    try {
        // From the trusted period requirement, never from the header's own
        // claims: a peer that picked its own difficulty would otherwise be
        // proving its work against a target it chose.
        const CTAMDifficultyTriple difficulty = BuildCtamDifficulty(expected);
        if (expected_parent_context_size == 0) {
            expected_parent_context_size = difficulty.major_ctam_difficulty_context_size;
        }

        const auto status = client.Status();

        const auto post_on_observed_generation =
            [&](std::span<const unsigned char> work_bytes,
                const CTAMDifficultyTriple& work_difficulty,
                uint64_t clone_from) {
                if (status.bng_height && status.bng_block_hash) {
                    return client.PostCtaSha256Message(
                        work_bytes, work_difficulty, /*keep_branch=*/true, clone_from,
                        *status.bng_height, *status.bng_block_hash);
                }
                return client.PostCtaSha256Message(
                    work_bytes, work_difficulty, /*keep_branch=*/true, clone_from);
            };

        std::optional<RetainedVerificationBranch> parent_branch;
        {
            std::lock_guard lock{g_verification_branches_mutex};
            const auto it{g_verification_branches.find({m_endpoint, expected_parent_hash.ToString()})};
            if (it != g_verification_branches.end()) {
                // One term, since CTAM-0008: trunk_hash chains on every commit
                // -- checkpointed or not -- and never repeats, so equality is a
                // complete generation check. This was a three-term match on
                // (trunk_key, height, hash) only because no single term was an
                // identity: branch keys restart after every registry clear, so
                // the height and hash were carried to compensate.
                if (it->second.trunk_hash == status.trunk_hash) {
                    parent_branch = it->second;
                } else {
                    g_verification_branches.erase(it);
                }
            }
        }
        if (parent_branch) {
            try {
                const auto branch_info{client.GetBranch(parent_branch->branch_key)};
                if (branch_info.key != parent_branch->branch_key ||
                    branch_info.context_size != parent_branch->context_size ||
                    branch_info.orphan) {
                    parent_branch.reset();
                }
            } catch (const CtamRestError& e) {
                if (e.IsProblem("branch-not-found") || e.IsProblem("branch-orphaned")) {
                    parent_branch.reset();
                } else {
                    throw;
                }
            }
            if (!parent_branch) {
                std::lock_guard lock{g_verification_branches_mutex};
                g_verification_branches.erase({m_endpoint, expected_parent_hash.ToString()});
            }
        }

        uint64_t clone_from{0};
        if (parent_branch) {
            if (parent_branch->context_size != expected_parent_context_size) {
                throw VerificationStateError("CTAM retained verification branch has the wrong parent context size");
            }
            clone_from = parent_branch->branch_key;
        } else {
            // Still the genesis-is-uncommitted convention: the name says "the
            // parent is genesis, so the trunk holds the parent's state", but
            // the trunk holds S0 and genesis's state is S1, which does not
            // exist because the transition is computed and discarded. Only
            // spec/08-genesis-and-height-zero.md §7 dissolves this; what
            // CTAM-0008 fixes here is that the S0 half is now a real check --
            // context size and seed blob included -- rather than a shape test.
            const bool parent_is_zero_state{
                expected_parent_height == 0 && IsCtamInitialState(status, params)
            };
            if ((!status.bng_height || !status.bng_block_hash) && !parent_is_zero_state) {
                throw VerificationStateError("CTAM trunk has no BNG checkpoint for branch-based verification");
            }

            const bool parent_is_trunk{
                parent_is_zero_state ||
                (*status.bng_height == static_cast<uint64_t>(expected_parent_height) &&
                 *status.bng_block_hash == expected_parent_hash.ToString())};

            // Resolve the observed CTAM checkpoint against BNG's active-chain
            // ancestry. This lets a side-chain parent rewind to the actual
            // common ancestor and replay its own lineage instead of asking
            // CTAM to rewind directly to a hash that is not in its journal.
            const CBlockIndex* observed_trunk_index{nullptr};
            if (!parent_is_zero_state && active_tip_index != nullptr &&
                *status.bng_height <= static_cast<uint64_t>(active_tip_index->nHeight)) {
                const CBlockIndex* candidate{
                    active_tip_index->GetAncestor(static_cast<int>(*status.bng_height))};
                if (candidate != nullptr &&
                    candidate->GetBlockHash().ToString() == *status.bng_block_hash) {
                    observed_trunk_index = candidate;
                }
            }
            const bool trunk_is_parent_ancestor{
                !parent_is_zero_state && !parent_is_trunk && expected_parent_index != nullptr &&
                *status.bng_height < static_cast<uint64_t>(expected_parent_height) &&
                expected_parent_index->GetAncestor(static_cast<int>(*status.bng_height)) != nullptr &&
                expected_parent_index->GetAncestor(static_cast<int>(*status.bng_height))->GetBlockHash().ToString() ==
                    *status.bng_block_hash};
            const bool parent_is_trunk_ancestor{
                !parent_is_zero_state && !parent_is_trunk &&
                observed_trunk_index != nullptr && expected_parent_index != nullptr &&
                expected_parent_height < observed_trunk_index->nHeight &&
                observed_trunk_index->GetAncestor(expected_parent_height) == expected_parent_index};
            const CBlockIndex* common_ancestor{
                observed_trunk_index != nullptr && expected_parent_index != nullptr
                    ? LastCommonAncestor(observed_trunk_index, expected_parent_index)
                    : nullptr};
            const bool parent_is_divergent{
                common_ancestor != nullptr &&
                common_ancestor != observed_trunk_index &&
                common_ancestor != expected_parent_index};

            disposable_base = parent_is_zero_state
                ? client.CreateBranch()
                : client.CreateBranch(*status.bng_height, *status.bng_block_hash);
            if (parent_is_zero_state) {
                // Every other path pairs the fork with the trunk's checkpoint,
                // which is what makes a concurrent tip movement a typed,
                // fail-closed tip-mismatch. S0 has no (height, hash) pair, so
                // this path had nothing to pair against and was the one path
                // that failed *open* on a trunk that moved under it.
                //
                // POST /branches still accepts only a height/hash precondition,
                // so the check cannot be made before the fork -- but since
                // CTAM-0008 the branch reports which trunk generation it
                // actually landed on, so it can be made after. One extra round
                // trip on a path taken once per genesis-parented header.
                const auto forked{client.GetBranch(disposable_base)};
                if (forked.parent_trunk_hash != status.trunk_hash) {
                    throw VerificationStateError(
                        "CTAM trunk moved while forking from the initial trunk state");
                }
            }
            clone_from = disposable_base;

            uint32_t branch_context_size{status.context_size};
            const auto replay_known_lineage =
                [&](const CBlockIndex* base, const CBlockIndex* target) {
                    std::vector<const CBlockIndex*> lineage;
                    for (const CBlockIndex* walk{target}; walk != base; walk = walk->pprev) {
                        if (walk == nullptr) {
                            throw VerificationStateError("CTAM verification lineage does not descend from its selected base");
                        }
                        lineage.push_back(walk);
                    }
                    for (auto it{lineage.rbegin()}; it != lineage.rend(); ++it) {
                        // These headers come from the block index, so they were
                        // already checked against their own period's requirement
                        // when accepted. Their fields are trusted here, which is
                        // why this path may build difficulty from the header --
                        // unlike the candidate below.
                        const CBlockHeader known_header{(*it)->GetBlockHeader()};
                        if (known_header.nMajorWorkCtxSize != branch_context_size) {
                            throw VerificationStateError("CTAM cannot rebuild a verification lineage across an uncommitted context-size transition");
                        }
                        const auto known_work{BuildCtamHeaderMiningWork(known_header)};
                        const auto known_result{post_on_observed_generation(
                            known_work.work_bytes, BuildCtamDifficulty(known_header), clone_from)};
                        if (!known_result.branch_kept || known_result.branch_key == 0 ||
                            !DigestMeetsTarget(known_result.digest, known_header.nBits)) {
                            throw VerificationStateError("CTAM failed to rebuild a previously accepted verification lineage");
                        }
                        client.DeleteBranch(clone_from);
                        clone_from = known_result.branch_key;
                        disposable_base = clone_from;
                    }
                };

            if (trunk_is_parent_ancestor) {
                // A commit between two headers messages clears CTAM's branch
                // registry even though the later message may start at an
                // already-accepted header ahead of the committed trunk.
                // Reconstruct that known ancestry oldest-first on a fresh
                // branch. This is read-only: the rebuilt lineage is retained
                // only as the candidate header's clone source.
                replay_known_lineage(
                    expected_parent_index->GetAncestor(static_cast<int>(*status.bng_height)),
                    expected_parent_index);
            } else if (!parent_is_trunk) {
                const CBlockIndex* rewind_target{
                    parent_is_trunk_ancestor
                        ? expected_parent_index
                        : parent_is_divergent
                            ? common_ancestor
                            : nullptr};
                const bool direct_historical_parent{
                    expected_parent_index == nullptr &&
                    expected_parent_height > 0 &&
                    static_cast<uint64_t>(expected_parent_height) < *status.bng_height};
                if (rewind_target == nullptr && !direct_historical_parent) {
                    throw VerificationStateError("CTAM has no retained verification lineage for the requested header parent");
                }
                const int rewind_height{
                    rewind_target != nullptr ? rewind_target->nHeight : expected_parent_height};
                const std::string rewind_hash{
                    rewind_target != nullptr
                        ? rewind_target->GetBlockHash().ToString()
                        : expected_parent_hash.ToString()};
                const uint32_t rewind_context_size{
                    rewind_target != nullptr
                        ? rewind_target->nMajorWorkCtxSize
                        : expected_parent_context_size};
                if (rewind_height <= 0 ||
                    rewind_height >= static_cast<int>(*status.bng_height)) {
                    throw VerificationStateError("CTAM cannot rewind to the requested header parent");
                }
                const uint64_t distance{
                    *status.bng_height - static_cast<uint64_t>(rewind_height)};
                if (distance > status.rewind_usable_depth) {
                    throw VerificationStateError("CTAM header parent is outside the live rewind runway");
                }
                const auto rewound{client.RewindBranch(
                    disposable_base,
                    *status.bng_height, *status.bng_block_hash, status.context_size,
                    static_cast<uint64_t>(rewind_height), rewind_hash,
                    rewind_context_size, distance)};
                if (rewound.status != "rewound" ||
                    rewound.branch_key != disposable_base ||
                    rewound.tip_height != *status.bng_height ||
                    rewound.tip_block_hash != *status.bng_block_hash ||
                    rewound.back_to_height != static_cast<uint64_t>(rewind_height) ||
                    rewound.back_to_block_hash != rewind_hash ||
                    rewound.num_of_commits != distance ||
                    rewound.context_size != rewind_context_size) {
                    throw VerificationStateError("CTAM rewound verification branch returned metadata for the wrong historical parent state");
                }
                branch_context_size = rewound.context_size;
                if (parent_is_divergent) {
                    replay_known_lineage(common_ancestor, expected_parent_index);
                }
            }
        }

        const CtamHeaderMiningWork work = BuildHeaderWork(header);
        const auto result{post_on_observed_generation(work.work_bytes, difficulty, clone_from)};
        disposable_result = result.branch_key;
        if (!result.branch_kept || result.branch_key == 0) {
            throw VerificationStateError("CTAM verification replay did not retain its ordered-run branch");
        }
        if (disposable_base != 0) {
            client.DeleteBranch(disposable_base);
            disposable_base = 0;
        }

        // The complete header proof: every work field must equal the trusted
        // period requirement, and the digest must meet the target derived from
        // it. This is the one place where header, expected tuple, and computed
        // work hash all exist, so it is where the whole rule is applied.
        // ContextualCheckBlockHeader has already rejected mismatched work fields
        // with their own error codes, so a false here means the target failed.
        if (!CheckHeaderProofOfWork(header, expected, uint256{result.digest}, params)) {
            LogWarning("CTAM proof-of-work validation rejected header %s: digest=%s does not meet expected nBits=%08x\n",
                       GetHeaderPreimageId(header).ToString(), HexStr(result.digest), expected.nBits);
            client.DeleteBranch(disposable_result);
            disposable_result = 0;
            return {
                .status = CtamVerificationStatus::INVALID_HEADER,
                .pow_hash = uint256{result.digest},
                .problem_code = {},
                .detail = "CTA-SHA256 digest does not meet the expected work requirement",
            };
        }

        {
            std::lock_guard lock{g_verification_branches_mutex};
            g_verification_branches[{m_endpoint, uint256{result.digest}.ToString()}] = {
                .branch_key = result.branch_key,
                .trunk_hash = status.trunk_hash,
                .context_size = difficulty.major_ctam_difficulty_context_size,
            };
        }
        disposable_result = 0; // retained for a later header's clone_from
        return {
            .status = CtamVerificationStatus::VALID,
            .pow_hash = uint256{result.digest},
            .problem_code = {},
            .detail = {},
        };
    } catch (const CtamRestError& e) {
        if (disposable_result != 0) {
            try { client.DeleteBranch(disposable_result); } catch (...) {}
        }
        if (disposable_base != 0) {
            try { client.DeleteBranch(disposable_base); } catch (...) {}
        }
        const CtamVerificationStatus status{
            e.IsProblem("tip-mismatch") ||
                    e.IsProblem("branch-not-found") ||
                    e.IsProblem("branch-orphaned")
                ? CtamVerificationStatus::TRUNK_MOVED
                : IsBranchStateProblem(e)
                    ? CtamVerificationStatus::BRANCH_STATE_MISMATCH
                    : CtamVerificationStatus::BACKEND_UNAVAILABLE};
        return {
            .status = status,
            .pow_hash = {},
            .problem_code = e.ProblemCode(),
            .detail = e.what(),
        };
    } catch (const VerificationStateError& e) {
        if (disposable_result != 0) {
            try { client.DeleteBranch(disposable_result); } catch (...) {}
        }
        if (disposable_base != 0) {
            try { client.DeleteBranch(disposable_base); } catch (...) {}
        }
        return {
            .status = CtamVerificationStatus::BRANCH_STATE_MISMATCH,
            .pow_hash = {},
            .problem_code = {},
            .detail = e.what(),
        };
    } catch (const std::exception& e) {
        if (disposable_result != 0) {
            try { client.DeleteBranch(disposable_result); } catch (...) {}
        }
        if (disposable_base != 0) {
            try { client.DeleteBranch(disposable_base); } catch (...) {}
        }
        return {
            .status = CtamVerificationStatus::BACKEND_UNAVAILABLE,
            .pow_hash = {},
            .problem_code = {},
            .detail = e.what(),
        };
    }
}

} // namespace node
