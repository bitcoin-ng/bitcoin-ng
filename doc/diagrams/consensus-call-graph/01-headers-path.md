# 1. The headers path, station by station

Eight stations from socket to block index. Each one is a separate *kind* of
check; the ordering is what makes the expensive ones cheap to reach.

```
S0  wire deserialization         net_processing.cpp   NetMsgType::HEADERS
S1  batch shape                  net_processing.cpp   CheckHeadersAreContinuous
S2  tuple selection              pow.cpp              Get{Branch,Claimed}PeriodWorkRequirementsForHeaderBatch
S3  work-field prefilter         pow.cpp              CheckHeaderProofOfWork  (2-arg overload)
S4  low-work headers sync        headerssync.cpp      HeadersSyncState
S5  anti-DoS work threshold      net_processing.cpp   TryLowWorkHeadersSync
S6  stateless header checks      validation.cpp       CheckBlockHeader
S7  contextual + CTAM proof      validation.cpp       ContextualCheckBlockHeader
S8  index insertion              blockstorage.cpp     AddToBlockIndex
```

---

## S0 — wire

`src/net_processing.cpp`, `ProcessMessage()`:

```cpp
if (msg_type == NetMsgType::HEADERS)
{
    std::vector<CBlockHeader> headers;

    // Bypass the normal CBlock deserialization, as we don't want to risk deserializing 2000 full blocks.
    unsigned int nCount = ReadCompactSize(vRecv);
    if (nCount > m_opts.max_headers_result) {
        Misbehaving(*peer, strprintf("headers message size = %u", nCount));
        return;
    }
    headers.resize(nCount);
    for (unsigned int n = 0; n < nCount; n++) {
        vRecv >> headers[n];
        ReadCompactSize(vRecv); // ignore tx count; assume it is 0.
    }

    ProcessHeadersMessage(pfrom, *peer, std::move(headers), /*via_compact_block=*/false);
```

At this point nothing is known about the batch except that it parsed. A BNG
header is 119 bytes (`BNG_HEADER_V2_SIZE`), 39 more than Core's 80:

```cpp
// src/primitives/block.h
SERIALIZE_METHODS(CBlockHeader, obj)
{
    READWRITE(obj.nVersion, obj.hashPrevBlock, obj.hashMerkleRoot, obj.hashHistoryMMRRoot,
              obj.nTime, obj.nBits, obj.nMajorWorkCtxSize, obj.nMinorWorkRounds,
              obj.nHeight, obj.nNonce);
}
```

Four fields Core does not have: `hashHistoryMMRRoot`, `nMajorWorkCtxSize`,
`nMinorWorkRounds`, `nHeight`. Three of those four are *work claims*.

---

## S1 — batch shape

`CheckHeadersAreContinuous()` — the only check on this whole path that is a
hard, ban-worthy local judgement, because a batch that fails it contradicts
*itself* regardless of what it connects to:

```cpp
bool PeerManagerImpl::CheckHeadersAreContinuous(const std::vector<CBlockHeader>& headers) const
{
    uint256 hashLastBlock;
    std::optional<int64_t> last_claimed_height;
    for (const CBlockHeader& header : headers) {
        if (!hashLastBlock.IsNull() && header.hashPrevBlock != hashLastBlock) {
            return false;
        }
        // ... Evaluated in 64-bit so a predecessor claiming UINT32_MAX cannot wrap into its successor.
        if (last_claimed_height && static_cast<int64_t>(header.nHeight) != *last_claimed_height + 1) {
            return false;
        }
        last_claimed_height = static_cast<int64_t>(header.nHeight);
        hashLastBlock = header.GetHash();
    }
    return true;
}
```

Note `header.GetHash()` here: **identity**, chaining `hashPrevBlock` links. Not
work. See [02-identity-vs-work.md](02-identity-vs-work.md).

---

## S2 — tuple selection

The interesting BNG-specific station. Before any work can be checked, the node
must decide *what work was required* — and it must derive that from its own
index, never from the headers.

```cpp
// ProcessHeadersMessage()
const CBlockIndex* chain_start_header{nullptr};
std::optional<HeaderBatchWorkRequirements> period_work;
{
    LOCK(::cs_main);
    chain_start_header = m_chainman.m_blockman.LookupBlockIndex(headers.front().hashPrevBlock);
    const CBlockIndex* active_tip{m_chainman.ActiveChain().Tip()};

    if (const auto trusted{GetBranchPeriodWorkRequirementsForHeaderBatch(
            chain_start_header, active_tip, headers.size(), consensus)}) {
        period_work = HeaderBatchWorkRequirements{*trusted, /*trusted=*/true};
    } else if (chain_start_header == nullptr) {
        if (const auto claimed{GetClaimedPeriodWorkRequirementsForHeaderBatch(
                headers.front().nHeight, active_tip, headers.size(), consensus)}) {
            period_work = HeaderBatchWorkRequirements{*claimed, /*trusted=*/false};
        }
    }
}
```

Three outcomes, and the `trusted` flag carries which one happened:

| parent known | helper result | `period_work` | meaning |
|---|---|---|---|
| yes | inside tip's period, same boundary ancestor | `{tuple, trusted=true}` | we know the requirement |
| yes | declined | `nullopt` | we know we *don't* know |
| no | claimed height lands inside tip's period | `{tuple, trusted=false}` | a guess selected by the peer's own claim |

Both helpers funnel into one predicate — does the height span lie *strictly
inside* the active tip's retarget period:

```cpp
// src/pow.cpp — ActiveTipPeriodWorkRequirements(), anonymous namespace
if (active_tip == nullptr || header_count == 0 || first_height < 0 ||
    params.fPowAllowMinDifficultyBlocks) {
    return std::nullopt;
}

const int64_t interval{params.DifficultyAdjustmentInterval()};
if (header_count > static_cast<size_t>(std::numeric_limits<int64_t>::max()) ||
    static_cast<int64_t>(header_count) >= interval) {
    return std::nullopt;
}

const int64_t period_start{
    active_tip->nHeight - (static_cast<int64_t>(active_tip->nHeight) % interval)};
const int64_t last_height{first_height + static_cast<int64_t>(header_count) - 1};
if (first_height <= period_start || last_height >= period_start + interval) {
    return std::nullopt;
}

return WorkRequirements{
    .nBits = active_tip->nBits,
    .nMajorWorkCtxSize = std::max<uint16_t>(active_tip->nMajorWorkCtxSize, BNG_MAJOR_WORK_CTX_SIZE_DEFAULT),
    .nMinorWorkRounds = BNG_MINOR_WORK_ROUNDS_FIXED,
};
```

Every intermediate is `int64_t` because the claimed-height entry point feeds it
an attacker-chosen `uint32_t`.

The parent-derived entry point then adds the check the claimed one *cannot*
make — two forks inside the same numbered period can hold different tuples:

```cpp
// src/pow.cpp — GetBranchPeriodWorkRequirementsForHeaderBatch()
const int period_start{active_tip->nHeight - static_cast<int>(active_tip->nHeight % interval)};
if (first_parent->nHeight < period_start ||
    first_parent->GetAncestor(period_start) != active_tip->GetAncestor(period_start)) {
    return std::nullopt;
}
```

> **The invariant this rests on:** without the min-difficulty exception, the
> tuple `{nBits, nMajorWorkCtxSize, nMinorWorkRounds}` changes **only at a
> retarget boundary**. It is therefore reusable across a whole period — but it
> is *not* a function of height alone, because it depends on which block that
> branch crossed the boundary through.

---

## S3 — work-field prefilter

```cpp
bool PeerManagerImpl::CheckHeadersPoW(const std::vector<CBlockHeader>& headers,
                                      const HeaderBatchWorkRequirements* expected,
                                      const Consensus::Params& consensusParams, Peer& peer)
{
    const bool valid{expected != nullptr
        ? HasValidProofOfWork(headers, expected->requirements, consensusParams)
        : std::all_of(headers.cbegin(), headers.cend(), [&](const CBlockHeader& header) {
              return DeriveTarget(header.nBits, consensusParams.powLimit).has_value();
          })};
    if (!valid) {
        if (expected != nullptr && !expected->trusted) {
            LogDebug(BCLog::NET, "header batch failed the claimed-height work prefilter, ignoring (peer=%d)\n", peer.m_id);
            return false;   // ← drop, never ban
        }
        Misbehaving(peer, "header with invalid proof of work");
        return false;
    }
    return true;
}
```

`HasValidProofOfWork` is a one-liner over the pure 2-argument overload:

```cpp
// src/validation.cpp
bool HasValidProofOfWork(const std::vector<CBlockHeader>& headers,
                         const WorkRequirements& expected,
                         const Consensus::Params& consensusParams)
{
    return std::all_of(headers.cbegin(), headers.cend(),
            [&](const auto& header) { return CheckHeaderProofOfWork(header, expected, consensusParams); });
}
```

```cpp
// src/pow.cpp — the header-only half
bool CheckHeaderProofOfWork(const CBlockHeader& header, const WorkRequirements& expected,
                            const Consensus::Params& params)
{
    if (header.nBits != expected.nBits ||
        header.nMajorWorkCtxSize != expected.nMajorWorkCtxSize ||
        header.nMinorWorkRounds != expected.nMinorWorkRounds) {
        return false;
    }

    return DeriveTarget(expected.nBits, params.powLimit).has_value();
}
```

**No digest is computed here.** This station rejects *invented difficulty
claims*; it does not claim that work has been proved. That is the whole point of
the split — a peer cannot get us to spend a CTAM round-trip until its claimed
tuple already matches ours.

Three-valued outcome, and this is the first place the "cannot tell" concept
appears:

```
trusted tuple    + fail  →  Misbehaving()      "proof of misbehaviour"
untrusted tuple  + fail  →  drop batch, log    "cannot tell"  (an honest peer's
                                                fork may legitimately mismatch)
no tuple                 →  only DeriveTarget() sanity; let S7 decide
```

Banning on a cannot-tell would let an attacker get honest peers banned by
feeding them headers with mis-stated heights.

---

## S4 / S5 — anti-DoS on *claimed* work

Nothing here verifies work; it prices it, so a low-work spam chain can be
dropped before it costs index memory.

```cpp
// src/net_processing.cpp
arith_uint256 PeerManagerImpl::GetAntiDoSWorkThreshold()
{
    arith_uint256 near_chaintip_work = 0;
    LOCK(cs_main);
    if (m_chainman.ActiveChain().Tip() != nullptr) {
        const CBlockIndex *tip = m_chainman.ActiveChain().Tip();
        near_chaintip_work = tip->nChainWork - std::min<arith_uint256>(144*GetBlockProof(*tip), tip->nChainWork);
    }
    return std::max(near_chaintip_work, m_chainman.MinimumChainWork());
}

bool PeerManagerImpl::TryLowWorkHeadersSync(Peer& peer, CNode& pfrom, const CBlockIndex* chain_start_header, std::vector<CBlockHeader>& headers)
{
    arith_uint256 total_work = chain_start_header->nChainWork + CalculateClaimedHeadersWork(headers);
    ...
```

```cpp
// src/validation.cpp — "No verification of PoW is done."
arith_uint256 CalculateClaimedHeadersWork(std::span<const CBlockHeader> headers)
{
    arith_uint256 total_work{0};
    for (const CBlockHeader& header : headers) {
        CBlockIndex dummy(header);
        total_work += GetBlockProof(dummy);
    }
    return total_work;
}
```

`GetBlockProof()` on a *dummy index built from an unvalidated peer header* is
why it must be defensive about out-of-range dials — see
[03-chainwork-and-selection.md](03-chainwork-and-selection.md).

Inside `HeadersSyncState` the only difficulty rule available is Core's:

```cpp
// src/headerssync.cpp — ValidateAndProcessSingleHeader()
if (!PermittedDifficultyTransition(m_consensus_params, next_height,
            m_last_header_received.nBits, current.nBits)) { ... return false; }

if (next_height % HEADER_COMMITMENT_PERIOD == m_commit_offset) {
    m_header_commitments.push_back(m_hasher(current.GetHash()) & 1);
    ...
}

m_current_chain_work += GetBlockProof(CBlockIndex(current));
```

`PermittedDifficultyTransition` constrains `nBits` only. The memory dial has no
presync counterpart — see the open question in
[05-core-assumptions-that-broke.md](05-core-assumptions-that-broke.md).

---

## S6 — stateless header checks

`CheckBlockHeader()` is where Core does its PoW check. In BNG it does *no* PoW
at all:

```cpp
static bool CheckBlockHeader(const CBlockHeader& block, BlockValidationState& state,
                             const Consensus::Params& /*consensusParams*/, bool /*fCheckPOW*/ = true)
{
    if (::GetSerializeSize(block) != BNG_HEADER_V2_SIZE) {
        return state.Invalid(..., "bad-header-size", "serialized BNG header size mismatch");
    }
    if (block.nMajorWorkCtxSize < BNG_MAJOR_WORK_CTX_SIZE_DEFAULT) {
        return state.Invalid(..., "bad-major-work-ctx-size", "major work context size is below the BNG floor");
    }
    // ... only this bound keeps GetBlockProof()'s shift finite ...
    if (block.nMajorWorkCtxSize > BNG_MAJOR_WORK_CTX_SIZE_MAX) {
        return state.Invalid(..., "bad-major-work-ctx-size", "major work context size is above the BNG consensus maximum");
    }
    if (block.nMinorWorkRounds > BNG_MINOR_WORK_ROUNDS_MAX) { ... "bad-minor-work-rounds" ... }
    if (block.nMinorWorkRounds != BNG_MINOR_WORK_ROUNDS_FIXED) { ... "bad-minor-work-rounds" ... }

    // CTAM-backed proof-of-work is state-sensitive and is checked once the
    // previous block index is known in ContextualCheckBlockHeader().
    return true;
}
```

Both parameters are unnamed. `fCheckPOW` survives only as an ABI courtesy to
callers like `CheckBlock()`; there is nothing here for it to switch off.

---

## S7 — contextual checks and the actual proof

`AcceptBlockHeader()` orders the stations:

```cpp
uint256 hash = block.GetHash();
BlockMap::iterator miSelf{m_blockman.m_block_index.find(hash)};      // identity lookup
if (hash != GetConsensus().hashGenesisBlock) {
    if (miSelf != m_blockman.m_block_index.end()) { /* already known */ return true; }

    if (!CheckBlockHeader(block, state, GetConsensus())) { ... }      // S6

    CBlockIndex* pindexPrev = nullptr;
    BlockMap::iterator mi{m_blockman.m_block_index.find(block.hashPrevBlock)};
    if (mi == m_blockman.m_block_index.end()) {
        return state.Invalid(BlockValidationResult::BLOCK_MISSING_PREV, "prev-blk-not-found");
    }
    pindexPrev = &((*mi).second);
    if (pindexPrev->nStatus & BLOCK_FAILED_MASK) {
        return state.Invalid(BlockValidationResult::BLOCK_INVALID_PREV, "bad-prevblk");
    }
    if (!ContextualCheckBlockHeader(block, state, m_blockman, *this, pindexPrev)) { ... }   // S7
}
if (!min_pow_checked) {
    return state.Invalid(BlockValidationResult::BLOCK_HEADER_LOW_WORK, "too-little-chainwork");
}
CBlockIndex* pindex{m_blockman.AddToBlockIndex(block, m_best_header)};                      // S8
```

### S7a — derive the trusted tuple

```cpp
// src/validation.cpp — ContextualCheckBlockHeader()
const int nHeight = pindexPrev->nHeight + 1;
const Consensus::Params& consensusParams = chainman.GetConsensus();
const WorkRequirements expected{ExpectedWorkRequirements(pindexPrev, block, consensusParams)};
```

```cpp
// src/validation.cpp, anonymous namespace — the single source of the tuple
WorkRequirements ExpectedWorkRequirements(const CBlockIndex* pindexPrev, const CBlockHeader& block,
                                          const Consensus::Params& consensusParams)
{
    WorkRequirements expected{GetNextWorkRequirements(pindexPrev, &block, consensusParams)};

    if (const std::optional<unsigned int> ctam_test_bits{CtamTestDiffBitsOverride()};
        ctam_test_bits && block.nBits == *ctam_test_bits) {
        expected.nBits = *ctam_test_bits;
    }
    return expected;
}
```

```cpp
// src/pow.cpp
WorkRequirements GetNextWorkRequirements(const CBlockIndex* pindexPrev, const CBlockHeader* pblock, const Consensus::Params& params)
{
    return {
        .nBits = GetNextWorkRequired(pindexPrev, pblock, params),
        .nMajorWorkCtxSize = GetNextCtamMajor(pindexPrev, params),
        .nMinorWorkRounds = BNG_MINOR_WORK_ROUNDS_FIXED,
    };
}
```

Which dial moves is chosen by the *parent's median time past*, not by height:

```cpp
DualPowAdjustment GetDualPowAdjustment(const CBlockIndex* pindexPrev, const Consensus::Params& params)
{
    const int64_t parent_mtp{pindexPrev->GetMedianTimePast()};
    const int64_t week_index{parent_mtp <= params.dual_pow_epoch ? 0 :
        (parent_mtp - params.dual_pow_epoch) / params.dual_pow_week_seconds};
    return week_index % 2 == 0 ? DualPowAdjustment::ENERGY : DualPowAdjustment::MEMORY;
}
```

and each dial freezes while the other retargets:

```cpp
unsigned int GetNextWorkRequired(...)
{
    // GIP-0003 freezes energy difficulty throughout memory-adjustment weeks, ...
    if (GetDualPowAdjustment(pindexLast, params) != DualPowAdjustment::ENERGY) {
        return pindexLast->nBits;
    }
    ...  // otherwise: Core's retarget, unchanged
}

uint16_t GetNextCtamMajor(const CBlockIndex* pindexPrev, const Consensus::Params& params)
{
    const uint16_t previous{std::max<uint16_t>(pindexPrev->nMajorWorkCtxSize, BNG_MAJOR_WORK_CTX_SIZE_DEFAULT)};
    if ((pindexPrev->nHeight + 1) % params.DifficultyAdjustmentInterval() != 0 ||
        params.fPowNoRetargeting ||
        GetDualPowAdjustment(pindexPrev, params) != DualPowAdjustment::MEMORY) {
        return previous;
    }
    ...
    int delta{0};
    if (actual_timespan <= params.nPowTargetTimespan / 2) delta = 1;
    else if (actual_timespan >= params.nPowTargetTimespan * 2) delta = -1;

    const int adjusted{std::clamp<int>(static_cast<int>(previous) + delta,
        BNG_MAJOR_WORK_CTX_SIZE_DEFAULT, BNG_MAJOR_WORK_CTX_SIZE_MAX)};
    return static_cast<uint16_t>(adjusted);
}
```

The memory dial is a base-2 exponent, so it moves by at most **one step per
retarget period** — a 2× cost change, deliberately far coarser than the energy
dial's 4× window.

### S7b — bind the claims

```cpp
if (block.nBits != expected.nBits) {
    return state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER, "bad-diffbits", "incorrect proof of work");
}
if (block.nMajorWorkCtxSize != expected.nMajorWorkCtxSize) {
    return state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER, "bad-ctam-major", "incorrect CTAM major work context size");
}
// The header's claimed height, measured against the only height that is authoritative: the connected parent's.
if (block.nHeight != static_cast<uint32_t>(nHeight)) {
    return state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER, "bad-height", "incorrect block height in header");
}
```

Same shape three times: *trusted value, then equality.* After this point the
header's own fields and the trusted tuple are interchangeable — which is exactly
what licenses the CTAM call below to use `expected`.

### S7c — the CTAM proof

```cpp
if (fCheckPOW) {
    const node::CtamVerificationResult ctam_result{CheckCtamProofOfWork(block, expected, pindexPrev, chainman)};
    switch (ctam_result.status) {
    case node::CtamVerificationStatus::VALID:
        break;
    case node::CtamVerificationStatus::INVALID_HEADER:
        return state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER, "high-hash", ctam_result.detail);
    case node::CtamVerificationStatus::BRANCH_STATE_MISMATCH:
        return state.Error("ctam-state-mismatch: " + ctam_result.detail);
    case node::CtamVerificationStatus::TRUNK_MOVED:
        return state.Error("ctam-trunk-moved: " + ctam_result.detail);
    case node::CtamVerificationStatus::BACKEND_UNAVAILABLE:
        return state.Error("ctam-unavailable: " + ctam_result.detail);
    }
}
```

**This switch is the load-bearing BNG design decision.** Core's PoW check is a
predicate; BNG's is three-valued:

| status | `BlockValidationState` | peer consequence |
|---|---|---|
| `VALID` | — | accept |
| `INVALID_HEADER` | `Invalid(BLOCK_INVALID_HEADER, "high-hash")` | `Misbehaving()` via `MaybePunishNodeForBlock` |
| `BRANCH_STATE_MISMATCH` / `TRUNK_MOVED` / `BACKEND_UNAVAILABLE` | `Error(...)` | **none** — our state, not their fault |

`state.Error()` is not `state.IsInvalid()`, so the punishment path is never
reached:

```cpp
// net_processing.cpp — ProcessHeadersMessage()
if (!processed) {
    if (state.IsInvalid()) {
        MaybePunishNodeForBlock(pfrom.GetId(), state, via_compact_block, "invalid header received");
        return;
    }
}
```

```cpp
// net_processing.cpp — MaybePunishNodeForBlock()
case BlockValidationResult::BLOCK_INVALID_HEADER:
case BlockValidationResult::BLOCK_INVALID_PREV:
    if (peer) Misbehaving(*peer, message);
    return;
case BlockValidationResult::BLOCK_HEADER_LOW_WORK:
    break;                                   // too little work is not misbehaviour
```

### S7d — down to the daemon

```cpp
// src/validation.cpp, anonymous namespace
node::CtamVerificationResult CheckCtamProofOfWork(const CBlockHeader& block,
                                                  const WorkRequirements& expected,
                                                  const CBlockIndex* pindexPrev,
                                                  const ChainstateManager& chainman)
{
    if (pindexPrev == nullptr) { return {.status = BRANCH_STATE_MISMATCH, ...}; }
    node::CtamMiningBackend* backend{chainman.GetCtamMiningBackend()};
    if (backend == nullptr) { return {.status = BACKEND_UNAVAILABLE, ...}; }
    return backend->VerifyHeader(block, expected, chainman.GetConsensus(),
                                 pindexPrev->nHeight, pindexPrev->GetBlockHash(),
                                 pindexPrev->nMajorWorkCtxSize, pindexPrev,
                                 chainman.ActiveChain().Tip());
}
```

`VerifyHeader` retries `VerifyHeaderOnce` exactly once on `TRUNK_MOVED`:

```cpp
for (int attempt{0}; attempt < 2; ++attempt) {
    CtamVerificationResult result{VerifyHeaderOnce(...)};
    if (result.status != CtamVerificationStatus::TRUNK_MOVED || attempt != 0) {
        return result;
    }
    InvalidateCtamVerificationBranches(m_endpoint);
    LogDebug(BCLog::CTAM, "CTAM trunk moved while verifying header %s; rebuilding verification state once\n", ...);
}
```

`VerifyHeaderOnce` is the CTAM-layer branch dance. Its shape, ignoring error
handling:

```cpp
LOCK(GetCtamVerificationGenerationMutex());          // never GetCtamTrunkMutex(): verification does not commit

const CTAMDifficultyTriple difficulty = BuildCtamDifficulty(expected);   // ← expected, not header
const auto status = client.Status();

// 0. already committed exactly at this block? nothing to replay.
if (CtamTrunkMatchesBlock(status, expected_parent_height + 1, header.GetHash(),
                          difficulty.major_ctam_difficulty_context_size)) {
    return {.status = VALID};
}

// 1. retained branch for this parent, from the previous header in the same batch?
//    Matched on the *complete* observed checkpoint, not just trunk_key.
if (it->second.trunk_key == status.trunk_key &&
    it->second.trunk_height == status.bng_height &&
    it->second.trunk_block_hash == status.bng_block_hash) { parent_branch = it->second; }

// 2. otherwise build a base: CreateBranch() from the observed trunk, then one of
//      - trunk_is_parent_ancestor  → replay_known_lineage(trunk, parent)
//      - parent_is_trunk_ancestor  → RewindBranch(... to parent ...)
//      - parent_is_divergent       → RewindBranch(... to common_ancestor ...) + replay
//      - direct_historical_parent  → RewindBranch(... to parent height/hash ...)
//    with `distance > status.rewind_usable_depth` throwing VerificationStateError.

// 3. replay the candidate header on that base
const CtamHeaderMiningWork work = BuildHeaderWork(header);
const auto result{post_on_observed_generation(work.work_bytes, difficulty, clone_from)};

// 4. the complete rule, the one place header + tuple + digest all exist
if (!CheckHeaderProofOfWork(header, expected, uint256{result.digest}, params)) {
    client.DeleteBranch(disposable_result);
    return {.status = INVALID_HEADER, .detail = "CTA-SHA256 digest does not meet the expected work requirement"};
}

// 5. retain this branch as the *next* header's clone source
g_verification_branches[{m_endpoint, header.GetHash().ToString()}] = { ... };
```

Step 5 is why `ProcessNewBlockHeaders` holds `cs_main` across the whole batch:
each header's retained branch is the next header's `clone_from`, so an ordered
2000-header run is one extending branch, not 2000 ancestry replays.

And step 4 is the complete rule, in three lines:

```cpp
// src/pow.cpp
bool CheckHeaderProofOfWork(const CBlockHeader& header, const WorkRequirements& expected,
                            const uint256& work_hash, const Consensus::Params& params)
{
    if (!CheckHeaderProofOfWork(header, expected, params)) return false;

    // expected.nBits, never header.nBits: the header's claim is only usable
    // because the header-only check above proved it equals the trusted value.
    return CheckProofOfWork(work_hash, expected.nBits, params);
}
```

---

## S8 — index insertion

```cpp
// src/node/blockstorage.cpp — AddToBlockIndex()
pindexNew->nChainWork = (pindexNew->pprev ? pindexNew->pprev->nChainWork : 0) + GetBlockProof(*pindexNew);
```

One line, and it is the only place the two cost dimensions get collapsed into
the single number chain selection compares. Continue in
[03-chainwork-and-selection.md](03-chainwork-and-selection.md).
