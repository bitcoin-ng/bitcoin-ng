# 01 — The retarget schedule

**Normative.** Defines when each difficulty dial may change and to what value.

Concept: [`00-two-dials.md`](00-two-dials.md). Enforcement: [`06-header-validation.md`](06-header-validation.md).
Why these rules and not others: [`../rationale/decisions.md`](../rationale/decisions.md) §5.1, §5.3, §5.4.

---

## 1. Consensus parameters

| Parameter | Meaning |
|---|---|
| `dual_pow_epoch` | Unix time from which adjustment weeks are counted — each network's genesis time |
| `dual_pow_week_seconds` | Length of one adjustment week (mainnet `604800`) |
| `nPowTargetTimespan` | One retarget period (mainnet `604800` — one week, 1008 blocks) |
| `BNG_MAJOR_WORK_CTX_SIZE_DEFAULT` | Consensus **floor** for the memory dial: `27` |
| `BNG_MAJOR_WORK_CTX_SIZE_MAX` | Consensus **maximum** for the memory dial: `63` |
| `BNG_MINOR_WORK_ROUNDS_FIXED` | CTA-SHA256 rounds: `16`. A consensus constant that never moves |

Mainnet sets `nPowTargetTimespan == dual_pow_week_seconds`, so one retarget period is one
adjustment week. That is what makes each dial adjust every *other* week: biweekly per dial, one dial
per week.

Regtest deliberately runs two periods per week (`nPowTargetTimespan = 2400`,
`dual_pow_week_seconds = 4800`) so a boundary is always reachable inside a test's week. Regtest
retargeting is **opt-in** behind `-test=powretargeting`; frozen difficulty remains the regtest
default so the inherited Bitcoin Core test corpus stays valid.

## 2. Which dial adjusts

```text
week_number = 1 + floor((parent_mtp - dual_pow_epoch) / dual_pow_week_seconds)

odd  week → ENERGY: recompute nBits;             nMajorWorkCtxSize carries forward
even week → MEMORY: recompute nMajorWorkCtxSize; nBits carries forward
```

- Parity derives from the **parent block's median time past**, never the candidate's `nTime`. A
  miner cannot choose which dial its block adjusts.
- Blocks at or before `dual_pow_epoch` are treated as week one (ENERGY), so synthetic test chains
  stay well-defined.
- `GetDualPowAdjustment` implements this over a **0-based** `week_index` (`ENERGY` when even).
  `week_index = week_number - 1`; the two statements are the same rule.

## 3. When a recompute may fire

A recompute fires **only** at a retarget-period boundary — `height % DifficultyAdjustmentInterval() == 0`
— and **only** for the dial whose week it is. Everywhere else, both values are copied from the
parent. Nothing else may move them.

```text
GetNextWorkRequired(pindexPrev, …)  = pindexPrev->nBits              during a MEMORY week
GetNextCtamMajor(pindexPrev, …)     = pindexPrev->nMajorWorkCtxSize   during an ENERGY week
```

Both functions short-circuit to the parent's value for the whole of the other dial's week,
including off-boundary blocks of their own week.

### 3.1 The min-difficulty exception is energy-only

On `fPowAllowMinDifficultyBlocks` networks (testnet, testnet4, regtest) the inherited 20-minute rule
can change `nBits` per block — but the MEMORY-week freeze returns **before** that branch, so the
exception cannot fire during a memory week. Energy stays frozen there even for an over-spaced block.

This is the one case where `nBits` is not period-constant, and it is why every prefilter that reuses
a tuple across blocks conservatively declines these networks ([`07-p2p-headers.md`](07-p2p-headers.md)).

### 3.2 Boundaries are height-based, parity is time-based

They stay in lockstep only while the chain runs on schedule. Off schedule, a week can contain zero
boundaries (slow blocks — neither dial moves) or several (fast blocks — the *same* dial adjusts
repeatedly, bounded each time). Accepted: it self-corrects, because the dial that is moving is the
one being pushed back toward schedule. The one exception, where it does not self-correct promptly,
is a memory dial pinned at the floor — see [`../STATUS.md`](../STATUS.md) C-02.

## 4. Energy: `nBits`

Bitcoin Core's retarget arithmetic, **verbatim**. The observed timespan is clamped to
`[nPowTargetTimespan/4, nPowTargetTimespan×4]`, so energy difficulty moves at most 4× per
adjustment. The formula, the clamp and `powLimit` handling are untouched. The only BNG change is
*when* it runs.

Each dial measures across its **own** period (`nPowTargetTimespan`), not across the two-week gap
between its own adjustments.

## 5. Memory: `nMajorWorkCtxSize`

`nMajorWorkCtxSize` is a base-2 exponent — the miner must hold `2^m` bytes of context, so difficulty
is `≈ 2^m`. The same clamped timespan is quantised to whole exponent steps and capped to
`{-1, 0, +1}`.

With `T = nPowTargetTimespan` and `r = clamp(actual, T/4, 4T) / T`:

```text
delta = clamp(trunc(-log2 r), -1, +1)
```

| `r` | blocks are | `delta` | per-attempt memory cost |
|---|---|---|---|
| `r ≤ 1/2` | ≥2× too fast | **+1** | ×2 |
| `1/2 < r < 2` | within 2× either way | **0** | unchanged |
| `r ≥ 2` | ≥2× too slow | **−1** | ÷2 |

Then clamped to `[27, 63]`. **Integer arithmetic only** — no floating point on a consensus path.

Two properties of this rule are deliberate, not side effects:

- **The factor-4 dead zone.** `nBits` at `r = 1.5` loosens by exactly 1.5×; memory does not move at
  all. The memory dial reacts to gross moves and ignores drift. The model measures period timespans
  on a steady chain as sitting 15σ from the nearest step boundary — the dead zone is unreachable in
  normal operation, not merely wide.
- **The cap halves the nominal jump limit**, from Bitcoin's 4× to 2×. A memory step does not only
  *price* miners, it *excludes* them: anyone who cannot hold `2^m` stops mining entirely. A `+2`
  step measured across a typical population costs ~5.6×, not 4× — more than one energy retarget,
  itself clamped at 4×, can undo. See [`../analysis/model/README.md`](../analysis/model/README.md).

### 5.1 The floor is absolute

Never below 27. A would-be step under it carries 27 forward, that memory week adjusts nothing, and
**the boundary is not handed to the energy dial**. The consequence of that last clause is C-02.

### 5.2 The maximum is consensus, not a daemon limit

`BNG_MAJOR_WORK_CTX_SIZE_MAX = 63` is enforced statelessly in `CheckBlockHeader` beside the floor
and clamped in `GetNextCtamMajor`. It is not a courtesy mirror of the daemon's physical ceiling: it
is what bounds the chainwork shift in [`05-chainwork.md`](05-chainwork.md), and a bound living in
one daemon build is not a bound.

## 6. The resulting invariant: branch-period constancy

Away from a boundary, the complete work requirement
`{nBits, nMajorWorkCtxSize, nMinorWorkRounds}` is copied unchanged from the parent. So it is
constant **within a period, on one branch** — and that qualifier is load-bearing:

> A boundary computes its tuple from **branch-local** history: that branch's previous tuple, its
> retarget-window timestamps, and its parent's median time past. Two forks occupying the same
> numbered period can carry **different** tuples if they entered it through different boundary
> blocks.

Therefore the tuple is **not** globally determined by height, and the active tip is an authoritative
source for another branch's tuple only after proving shared period-boundary ancestry. The exact
eligibility test, and the cases where the answer must be *cannot tell*, are in
[`07-p2p-headers.md`](07-p2p-headers.md).

`PermittedDifficultyTransition` is unaffected by any of this: a carry-forward at an interval height
is always inside the permitted band, and off-interval it is exact equality.
