# 05 — Chainwork prices both dials

**Normative.** Defines how a block contributes to `nChainWork`, and what chain selection therefore
measures.

Decision and the argument it superseded: [`../rationale/decisions.md`](../rationale/decisions.md)
§5.2 (2026-08-02, reversing 2026-07-28).

---

## 1. The formula

Total mining cost is *attempts × cost-per-attempt* ([`00-two-dials.md`](00-two-dials.md)). Bitcoin's
`GetBlockProof` computes the first factor and implicitly fixes the second at 1. BNG has a second
factor and must state it:

```c++
arith_uint256 GetBlockProof(const CBlockIndex& block)
{
    arith_uint256 bnTarget;
    bool fNegative, fOverflow;
    bnTarget.SetCompact(block.nBits, &fNegative, &fOverflow);
    if (fNegative || fOverflow || bnTarget == 0) return 0;

    // Energy: expected hash attempts. Bitcoin Core's expression, unchanged.
    const arith_uint256 attempts{(~bnTarget / (bnTarget + 1)) + 1};

    // Memory: cost per attempt, relative to the floor, so a floor-context
    // block scores exactly what Core would score it.
    const uint16_t ctx{std::max(block.nMajorWorkCtxSize, BNG_MAJOR_WORK_CTX_SIZE_DEFAULT)};
    if (ctx > BNG_MAJOR_WORK_CTX_SIZE_MAX) return 0;   // rejected upstream; defensive
    const unsigned shift{static_cast<unsigned>(ctx - BNG_MAJOR_WORK_CTX_SIZE_DEFAULT)};

    // Deterministic saturation. Unreachable in practice — it needs
    // attempts >= 2^220 — but consensus code must not rest on unreachability.
    if (shift != 0 && (attempts >> (256 - shift)) != 0) return ~arith_uint256(0);

    return attempts << shift;
}
```

One line of substance: `attempts << (ctx - 27)`. A `+1` memory step doubles the block's contribution,
matching the doubling of per-attempt memory cost.

`FindMostWorkChain` still never consults CTAM. It compares `nChainWork`; the memory factor enters
through a header field, not through daemon state.

## 2. Why the multiplier is relative to the floor

At `ctx == 27` the shift is zero and the function returns **bit-for-bit** what Bitcoin Core returns.
So every existing chainwork number, `nMinimumChainWork` constant and test expectation stays
numerically identical until the dial actually moves.

The absolute form `attempts × 2^ctx` would scale all chainwork by 2²⁷. A uniform scaling changes no
comparison, so it buys nothing and invalidates every hardcoded constant.

## 3. Why the divisor must be a compile-time constant

Normalising by the minimum or mean `nMajorWorkCtxSize` **across the chain** was considered as an
overflow remedy and is rejected — not on taste, but because it breaks the three properties chainwork
must have:

1. **Incremental.** `nChainWork = pprev->nChainWork + GetBlockProof(this)`, computed once when the
   index entry is created and never revised.
2. **Monotonic.** Extending a chain never lowers its work.
3. **Prefix-stable across branches.** Two branches sharing a prefix must assign that prefix the same
   work, so comparing them reduces to comparing the divergent suffixes.

A chain-wide minimum is a global property, so a new block with a lower `ctx` **retroactively
rewrites the contribution of every earlier block** (breaking 1 and 2), two branches normalise by
different minima so their **shared prefix contributes differently to each** (breaking 3), and it is
directly manipulable: include one very-low-`ctx` block and a branch inflates its own normalised
total.

## 4. Overflow does not bind, but it forces the consensus maximum

| quantity | value |
|---|---|
| Bitcoin cumulative chainwork after ~16 years | order of 2⁹⁵ |
| maximum shift (63 − 27) | 36 bits |
| scaled worst case | **2¹³¹** |
| headroom in `arith_uint256` | ~2¹²⁵ |

Overflowing the accumulated sum would need ~2²²⁰ of pre-scaling work, roughly 2¹²⁵× Bitcoin's. So
the simple multiplier is affordable and no normalisation is needed.

**But the bound only exists if the maximum is consensus.** A shift width bounded by an implementation
detail of one daemon build is not a bound at all. So `BNG_MAJOR_WORK_CTX_SIZE_MAX = 63` is enforced
in consensus ([`01-retarget-schedule.md`](01-retarget-schedule.md) §5.2). Closing that was a
prerequisite of this change, not a side effect.

## 5. `GetBlockEnergyProof`

`GetBlockProof(block)` — both dials, consensus, feeds `nChainWork` and chain selection.
`GetBlockEnergyProof(block)` — energy only, Core's exact expression. The attempts factor that
`GetBlockProof` scales, and the right quantity anywhere the answer is proportional to *time* or
*hashrate* rather than to *cost*.

### 5.1 `GetBlockProofEquivalentTime` deliberately keeps the full divisor

The obvious move — switch this function's divisor to `GetBlockEnergyProof(tip)` — **makes the
estimate worse, and was not done.**

It computes `r = |Δ nChainWork| × nPowTargetSpacing / D`. The numerator is a **chainwork**
difference, so every term already carries the memory factor. The quotient is a count of
*tip-equivalent blocks*, correct exactly when `D` is the tip's chainwork contribution. With that
divisor the memory factor cancels perfectly whenever the dial is constant across the span — the
overwhelmingly common case, since it moves at most one step per period — and the residual error is
bounded by the ratio of the dials across the span.

With an energy-only divisor against a two-dimensional numerator the units no longer match, and the
estimate inflates by `2^(ctx − 27)` even at a **constant** dial: an error that grows with the dial
instead of being bounded by its variation.

Removing the residual entirely would need a second cumulative accumulator on `CBlockIndex` holding
energy-only chain work — a disk-format field for an estimate whose only consumers are the
`fScriptChecks` shortcut and `STALE_RELAY_AGE_LIMIT`, neither consensus-critical. Not taken.

### 5.2 Caller audit

Every other caller wants cost, not time:

| caller | wants | uses |
|---|---|---|
| `nChainWork` accumulation (both sites) | cost | `GetBlockProof` |
| best-invalid "~6 blocks longer" warning | cost | `GetBlockProof` |
| `CalculateClaimedHeadersWork` | cost (vs `nMinimumChainWork`) | `GetBlockProof` |
| `GetAntiDoSWorkThreshold` | cost (vs `nChainWork`) | `GetBlockProof` |
| headerssync presync / redownload totals | cost (vs required work) | `GetBlockProof` |
| `GetBlockProofEquivalentTime` divisor | block count | `GetBlockProof` — §5.1 |

**Note on the peer-header callers.** They build a `CBlockIndex` from an **unvalidated** header, so
`nMajorWorkCtxSize` there is an attacker-chosen `uint16_t`. `GetBlockProof` is defensive — an
out-of-range dial scores zero, which can only under-count — but a claimed dial *inside* the range
still inflates claimed work by up to 2³⁶ before any proof exists. That is
[`../analysis/presync.md`](../analysis/presync.md) §3.1, and this change is what makes it urgent
([`../STATUS.md`](../STATUS.md) P-02).

## 6. The trade being accepted

Under the multiplier, a branch that takes a `+1` memory step **doubles its chainwork accrual rate
without hashing any more than before**. A miner already holding ample RAM therefore gains twice from
a high memory dial: it evicts competitors who cannot hold the context — the model puts a `+2` step
at ~5.6× rather than 4× for exactly that reason — *and* now scores double weight in chain selection.
That strengthens a centralisation pressure the previous rule sidestepped by pricing memory at zero.

The argument for accepting it: chain selection's one job is to track cost. Without the multiplier, a
branch that legitimately ran at a lower memory dial can outcompete one that cost strictly more to
produce. **A selection rule that ignores half the cost function is the worse failure**, and the
eviction pressure exists either way — the multiplier only makes the accounting honest about it.

Recorded as a **knowingly accepted trade**, not an oversight. If it proves too strong, the lever is
the exponent step cap, **not** the chainwork formula.

## 7. What survives from the superseded rule

- Both dials are consensus-determined from the parent chain, so a miner has no freedom to pick
  either and no way to buy chainwork with a memory choice.
- Two competing branches can disagree on week parity — parity comes from parent MTP, and their MTPs
  can fall on opposite sides of a week boundary — so one retargets energy while the other freezes
  it. The gap between their energy targets stays bounded by the 4× clamp; their memory dials now
  differ by at most one step per period, bounded the same way.
- No migration. BNG is pre-launch, and `-reindex` recomputes chainwork from headers anyway.
