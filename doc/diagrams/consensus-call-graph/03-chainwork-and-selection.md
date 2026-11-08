# 3. Chainwork, chain selection, and where time enters

Chain selection has exactly one job: track **cost**. GIP-0003 gives mining two
cost dimensions, so both have to appear in the number being compared.

## A. Two functions, deliberately distinct

```cpp
// src/chain.cpp — Core's expression, unchanged
arith_uint256 GetBlockEnergyProof(const CBlockIndex& block)
{
    arith_uint256 bnTarget;
    bool fNegative, fOverflow;
    bnTarget.SetCompact(block.nBits, &fNegative, &fOverflow);
    if (fNegative || fOverflow || bnTarget == 0)
        return 0;
    return (~bnTarget / (bnTarget + 1)) + 1;      // ≈ 2**256 / (target+1) = expected attempts
}

arith_uint256 GetBlockProof(const CBlockIndex& block)
{
    // Energy: expected hash attempts.
    const arith_uint256 attempts{GetBlockEnergyProof(block)};
    if (attempts == 0) return 0;

    // Memory: cost per attempt, expressed relative to the floor.
    const uint16_t ctx{std::max(block.nMajorWorkCtxSize, BNG_MAJOR_WORK_CTX_SIZE_DEFAULT)};
    if (ctx > BNG_MAJOR_WORK_CTX_SIZE_MAX) return 0;
    const unsigned shift{static_cast<unsigned>(ctx - BNG_MAJOR_WORK_CTX_SIZE_DEFAULT)};
    if (shift == 0) return attempts;

    // Deterministic saturation. Unreachable in practice -- it needs
    // attempts >= 2**220, i.e. a target <= 2**36 -- but consensus code must not
    // rest on unreachability.
    if ((attempts >> (256 - shift)) != 0) return ~arith_uint256(0);

    return attempts << shift;
}
```

```
GetBlockProof = attempts << (nMajorWorkCtxSize - 27)
                ^^^^^^^^     ^^^^^^^^^^^^^^^^^^^^^^^
                energy       memory (a +1 step doubles the block's contribution)
```

Three properties worth naming, because they are what the design turns on:

- **The base is a compile-time constant** (`BNG_MAJOR_WORK_CTX_SIZE_DEFAULT`),
  never a property of the chain. A chain-wide minimum or mean would break
  incrementality, monotonicity and prefix-stability across branches — and would
  be directly manipulable by including one low-context block.
- **At the floor the numbers are byte-identical to Core's.** `shift == 0`
  returns `attempts` unchanged.
- **It is defensive against garbage.** `block` may be a dummy index built from
  an unvalidated peer header (`CalculateClaimedHeadersWork`, `HeadersSyncState`),
  so it cannot assume `CheckBlockHeader` has run. An out-of-range dial scores
  zero, which can only under-count.

The `BNG_MAJOR_WORK_CTX_SIZE_MAX` bound in `CheckBlockHeader` is what makes the
shift width finite, and therefore what bounds the headroom of the cumulative
sum. That is why it is a *stateless* check applied to every header on every
path, including ones that never connect:

```cpp
// src/primitives/block.h
//! This is a *consensus* bound, not a restatement of the CTAM daemon's physical
//! ceiling that happens to share the value. ... A bound that lived in one daemon
//! build would not be a bound at all.
static constexpr uint16_t BNG_MAJOR_WORK_CTX_SIZE_MAX = 63;
```

## B. Where chainwork accumulates

```cpp
// src/node/blockstorage.cpp — AddToBlockIndex()
pindexNew->nChainWork = (pindexNew->pprev ? pindexNew->pprev->nChainWork : 0) + GetBlockProof(*pindexNew);

// src/node/blockstorage.cpp — LoadBlockIndexDB(), replaying after a restart
pindex->nChainWork = (pindex->pprev ? pindex->pprev->nChainWork : 0) + GetBlockProof(*pindex);
```

Two sites, same expression. Nothing else writes `nChainWork`.

## C. Where it is compared

```cpp
// src/node/blockstorage.cpp
bool CBlockIndexWorkComparator::operator()(const CBlockIndex* pa, const CBlockIndex* pb) const
{
    // First sort by most total work, ...
    if (pa->nChainWork > pb->nChainWork) return false;
    if (pa->nChainWork < pb->nChainWork) return true;

    // ... then by earliest time received, ...
    if (pa->nSequenceId < pb->nSequenceId) return false;
    if (pa->nSequenceId > pb->nSequenceId) return true;

    // Use pointer address as tie breaker ...
    if (pa < pb) return false;
    if (pa > pb) return true;
    return false;
}
```

Unchanged from Core. The two-dimensionality of GIP-0003 is entirely absorbed by
`GetBlockProof()`; selection itself never learns there are two dials.

```
setBlockIndexCandidates  (std::set ordered by CBlockIndexWorkComparator)
        │
        ▼
Chainstate::FindMostWorkChain()          validation.cpp
        │
        ▼
Chainstate::ActivateBestChain()  → ActivateBestChainStep() → ConnectTip() → ConnectBlock()
```

## D. Where *time* enters — and where it must not

`nTime` is not work. It appears in exactly these roles:

| role | site |
|---|---|
| median-time-past ordering | `block.GetBlockTime() <= pindexPrev->GetMedianTimePast()` → `"time-too-old"` |
| future bound | `block.Time() > NodeClock::now() + MAX_FUTURE_BLOCK_TIME` → `"time-too-new"` |
| timewarp guard (BIP94 nets) | `block.GetBlockTime() < pindexPrev->GetBlockTime() - MAX_TIMEWARP` |
| retarget window measurement | `nActualTimespan` in `CalculateNextWorkRequired` / `GetNextCtamMajor` |
| **which dial retargets** | `GetDualPowAdjustment()` — parent MTP, not height |
| BIP113 locktime cutoff | `ContextualCheckBlock()` |

The last of the "work" uses is the one Core also has, and it is the one place
work and time are deliberately converted into each other:

```cpp
// src/chain.cpp
int64_t GetBlockProofEquivalentTime(const CBlockIndex& to, const CBlockIndex& from,
                                    const CBlockIndex& tip, const Consensus::Params& params)
{
    arith_uint256 r;
    int sign = 1;
    if (to.nChainWork > from.nChainWork) { r = to.nChainWork - from.nChainWork; }
    else { r = from.nChainWork - to.nChainWork; sign = -1; }

    // Divide by the tip's *full* proof, not GetBlockEnergyProof(tip). The
    // numerator is a chainwork difference, which now carries the memory factor
    // in every term, so this quotient is a count of tip-equivalent blocks and
    // the memory factor cancels exactly whenever nMajorWorkCtxSize is constant
    // across the span -- which is the overwhelmingly common case, since the
    // dial moves by at most one step per retarget period.
    r = r * arith_uint256(params.nPowTargetSpacing) / GetBlockProof(tip);
    if (r.bits() > 63) { return sign * std::numeric_limits<int64_t>::max(); }
    return sign * int64_t(r.GetLow64());
}
```

Two callers, both non-consensus estimates:

```cpp
// src/validation.cpp — ConnectBlock(), deciding whether to skip script checks
fScriptChecks = (GetBlockProofEquivalentTime(*m_chainman.m_best_header, *pindex,
                                             *m_chainman.m_best_header, params.GetConsensus()) <= 60*60*24*7*2);

// src/net_processing.cpp — BlockRequestAllowed(), stale-relay age limit
(GetBlockProofEquivalentTime(*m_chainman.m_best_header, *pindex, *m_chainman.m_best_header,
                             m_chainparams.GetConsensus()) < STALE_RELAY_AGE_LIMIT);
```

The residual skew (a two-dimensional numerator over a two-dimensional
denominator, which only cancels exactly at a constant dial) is documented as
accepted: removing it would need a separate cumulative energy-only accumulator
on `CBlockIndex`, i.e. a new disk-format field, for an estimate feeding only
`fScriptChecks` and a relay age limit.

Note the deliberate asymmetry in what each function is for:

```cpp
// src/chain.h
/**
 * The energy half of a block's proof ...
 * This is *not* the chainwork contribution -- see GetBlockProof(). Use this only
 * where the quantity wanted is proportional to elapsed time or to hashrate,
 * where the memory dial does not appear.
 */
arith_uint256 GetBlockEnergyProof(const CBlockIndex& block);
```

> **Rule of thumb:** asking "how much did this chain cost?" → `GetBlockProof`.
> Asking "how long did this take / how fast is the network?" →
> `GetBlockEnergyProof`. Using the wrong one is silent and only visible as a
> `2^(ctx-27)` factor.
