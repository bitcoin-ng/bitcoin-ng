# GIP-0003 — Biweekly Difficulty Adjustment: Implementation Plan

Rewritten 2026-07-14, after GIP-0004 was implemented. The previous version of this plan predated
GIP-0004 and described machinery (a `nMemBits` field, an 84-byte header, `CheckDualProofOfWork`,
an in-tree `src/ctam.cpp` verifier, proof-placement questions) that is now either implemented
differently or unnecessary. None of that is planned work anymore.

**Mining and proof-of-work already work.** GIP-0003 is now exactly one thing: **make the two
difficulty values adjustable, alternating weekly** — energy difficulty (`nBits`) adjusts on one
week, memory difficulty (`nMajorWorkCtxSize`) on the other. Biweekly adjustment per difficulty.
The concept is summarized in [energy-vs-mem.md](energy-vs-mem.md).
The consensus ownership and validation order are specified in
[`ContextualCheckBlockHeader.md`](ContextualCheckBlockHeader.md).
The retarget rules and their consequences are simulated in [model/](model/) — see §6 item 2.

---

## 1. Current state (what GIP-0004 already provides)

Every block is mined and validated the same way: CTA-SHA256 (`csha256`) over the canonical
115-byte header, executed by the CTAM server.

- **Header** ([`src/primitives/block.h`](../../../../../src/primitives/block.h)) — 115 bytes,
  carrying both difficulty values plus the fixed minor rounds:
  - `nBits` (u32 compact) — energy difficulty: the target the header digest must meet
    (*how many attempts* a block costs).
  - `nMajorWorkCtxSize` (u16) — memory difficulty: the CTAM `context_size` exponent
    (*how expensive each attempt is*). Floor `BNG_MAJOR_WORK_CTX_SIZE_DEFAULT = 27` (~16 MiB).
  - `nMinorWorkRounds` (u8) — CTA-SHA256 rounds, consensus-fixed `16`.
- **Mining** — `src/node/ctam_miner.cpp` drives CTAM's `/mining` job API through
  [`src/crypto/ctam_client.{h,cpp}`](../../../../../src/crypto/ctam_client.h); job difficulty is
  read from the template header fields ([`src/node/ctam_miner.cpp:122`](../../../../../src/node/ctam_miner.cpp#L122)).
- **Validation** — `CheckCtamProofOfWork` ([`src/validation.cpp:111`](../../../../../src/validation.cpp#L111))
  replays the digest via CTAM and compares it against the `nBits` target at the memory cost
  demanded by the header. The legacy SHA256d check runs only when CTAM validation is disabled —
  test scaffolding, not consensus.
- **Energy difficulty is already dynamic and enforced.** The template sets
  `nBits = GetNextWorkRequired(...)` ([`src/node/miner.cpp:181`](../../../../../src/node/miner.cpp#L181));
  `ContextualCheckBlockHeader` rejects `bad-diffbits` on mismatch
  ([`src/validation.cpp:4236`](../../../../../src/validation.cpp#L4236)). It retargets on the
  inherited height interval — it knows nothing about weeks yet.
- **Memory difficulty is pinned.** The template hardcodes `27`
  ([`src/node/miner.cpp:183`](../../../../../src/node/miner.cpp#L183)); validation only checks the
  floor ([`src/validation.cpp:3960`](../../../../../src/validation.cpp#L3960)) — any value ≥ 27
  is accepted, and nothing ever emits anything but 27.
- **RPC** — `getblockheader` already exposes `bits`, `major_work_ctx_size`, `minor_work_rounds`
  ([`src/rpc/blockchain.cpp:170`](../../../../../src/rpc/blockchain.cpp#L170)).
- **CTAM state** — mining/validation fail closed if the header's `nMajorWorkCtxSize` disagrees
  with CTAM's live `context_size` (`RequireCtamTrunkState`,
  [`src/node/ctam_miner.cpp:73`](../../../../../src/node/ctam_miner.cpp#L73)).

## 2. What GIP-0003 adds

A weekly alternating retarget schedule for the two difficulty values:

```text
week_number = 1 + floor((parent_mtp - dual_pow_epoch) / week_seconds)

odd  week → recompute nBits            (energy);  nMajorWorkCtxSize carries forward
even week → recompute nMajorWorkCtxSize (memory); nBits carries forward
```

- Parity is derived from the **parent block's median time past**, never the candidate `nTime`
  (not miner-gameable).
- `dual_pow_epoch` and `week_seconds` (mainnet `604800`) are consensus params; regtest gets small
  values so tests can cross week boundaries with `setmocktime`.
- The recompute fires at the retarget period boundary *within* the matching week; between
  recomputes each value is copied from the parent unchanged.

Both adjustments obey the **same jump limits as inherited Bitcoin Core**
([`src/pow.cpp:86`](../../../../../src/pow.cpp#L86)): the observed timespan is clamped to
`[nPowTargetTimespan/4, nPowTargetTimespan*4]`, so difficulty moves at most 4× per period.

- **Energy**: reuse `CalculateNextWorkRequired` verbatim. The only change is *when* it runs
  (odd-week period boundaries) — the formula, clamp, and `powLimit` handling stay untouched.
- **Memory**: `nMajorWorkCtxSize` is a base-2 exponent (difficulty ≈ `2^ctx_size`), so the same
  4× bound maps to **±2 exponent steps** per period (`log2(4) = 2`): take the identically clamped
  timespan, quantize the ratio to whole exponent steps, floor at `27`
  ([`GetNextCtamMajor`, `src/pow.cpp:107`](../../../../../src/pow.cpp#L107)). With
  `T = nPowTargetTimespan` and `r = clamp(actual, T/4, 4T) / T`, the rule is
  **`delta = trunc(-log2 r)`** — count only *complete* factor-of-2 deviations, round toward zero:

  | `r` | blocks are | `delta` | memory cost |
  |---|---|---|---|
  | `r ≤ 1/4` | ≥4× too fast | **+2** | ×4 |
  | `1/4 < r ≤ 1/2` | 2–4× too fast | **+1** | ×2 |
  | `1/2 < r < 2` | within 2× either way | **0** | unchanged |
  | `2 ≤ r < 4` | 2–4× too slow | **−1** | ÷2 |
  | `r ≥ 4` | ≥4× too slow | **−2** | ÷4 |

  The clamp boundaries are the exact image of Bitcoin Core's under `log2`, but the middle row has
  no counterpart there: `nBits` at `r = 1.5` loosens by exactly 1.5×, while memory has a
  **factor-4 dead zone** in which it does not move at all. Open item 2 is about what follows from
  that.

## 3. Code changes

| Surface | Change |
|---|---|
| `src/consensus/params.h`, `src/kernel/chainparams.cpp` | Add `dual_pow_epoch`, `week_seconds`, per-network values; regtest overrides (short weeks, short retarget interval, retargeting enabled). |
| `src/pow.{h,cpp}` | Add week-parity helper (`parent_mtp` → which difficulty adjusts). Add `GetNextCtamMajor(pindexPrev, params)` implementing the §2 memory rule. Gate `GetNextWorkRequired`'s recompute events to odd weeks (carry-forward otherwise). |
| `src/node/miner.cpp` | Replace the hardcoded `nMajorWorkCtxSize = BNG_MAJOR_WORK_CTX_SIZE_DEFAULT` with `GetNextCtamMajor(...)` (line 183). `nBits` wiring already correct. |
| `src/validation.cpp` | In `ContextualCheckBlockHeader`, next to `bad-diffbits`: reject `bad-ctam-major` when `block.nMajorWorkCtxSize != GetNextCtamMajor(...)`. Keep the existing floor check. **Without this the memory retarget is unenforceable** (today any value ≥ 27 passes). |
| CTAM resize orchestration | When a retarget moves `nMajorWorkCtxSize` up, CTAM's live `context_size` must grow with it (the `minranseed.blob` transition, README §4) before the first block of the new period can be mined or verified; see GIP-0004 `protocol-extension.md`. Shrink semantics TBD. |
| RPC (optional) | Diagnostics only: expose which difficulty adjusts next / current week parity. No new consensus-facing fields needed. |

## 4. Tests

See [test.md](test.md) — Python functional tests for the two adjustment cases (energy week vs
memory week), the shared 4× / ±2-step jump limits, the carry-forward of the non-adjusting value,
the `bad-ctam-major` enforcement, and the cadence; plus an optional deterministic C++ mirror of
the clamp math.

## 5. Decisions

### 5.1 Energy gating — **week-gated. Decided 2026-07-28.**

Both dials are week-gated. There is no continuous retarget of either value.

- Every retarget-period boundary (`(height) % DifficultyAdjustmentInterval() == 0`) is an epoch
  boundary, and **exactly one dial recomputes there**, chosen by the parity of the week the
  **parent's median time past** falls in. Odd week → `nBits`; even week → `nMajorWorkCtxSize`.
- Everywhere else — off-boundary blocks, and the dial whose week it is not — both values are
  **copied from the parent**. Nothing else may move them.

This is what the code already does
([`src/pow.cpp`](../../../../../src/pow.cpp)): `GetNextWorkRequired` short-circuits to
`pindexLast->nBits` for the whole memory week, and `GetNextCtamMajor` returns the parent's value
for the whole energy week. `GetDualPowAdjustment` derives the parity from a **0-based**
`week_index` (`ENERGY` when even), which is the same rule as the 1-based `week_number` in §2 and
in the GIP text (odd → energy) — `week_index = week_number - 1`. Blocks at or before
`dual_pow_epoch` are treated as week one (energy) so synthetic test chains stay well-defined.

Consequences, all deliberate:

- **The min-difficulty exception is energy-only.** The freeze returns before the
  `fPowAllowMinDifficultyBlocks` branch, so on testnet/regtest the 20-minute rule cannot fire
  during a memory week. Energy stays frozen there even for an over-spaced block.
- **Each dial keeps Bitcoin's formula and clamp verbatim**, measured across its *own* period
  (`nPowTargetTimespan`) — not across the two-week gap between its own adjustments. Mainnet sets
  `nPowTargetTimespan = 604800` (one week, 1008 blocks) so one period == one week, which is what
  makes each dial adjust every *other* week: biweekly per dial, one dial per week.
- **Period boundaries are height-based while parity is time-based**, so they stay in lockstep only
  while the chain runs on schedule. Off schedule, a week can contain zero boundaries (slow blocks —
  neither dial moves that week) or several (fast blocks — the *same* dial adjusts repeatedly,
  bounded by 4× / ±2 steps each time). Accepted: it self-corrects, since the dial that is moving is
  the one being pushed back toward schedule. Regtest deliberately runs two periods per week
  (`nPowTargetTimespan = 2400`, `dual_pow_week_seconds = 4800`) so a boundary is always reachable
  inside a test's week.
- `PermittedDifficultyTransition` needs no change: a carry-forward at an interval height is
  always inside the permitted band, and off-interval it is exact equality.

### 5.2 Chainwork — **`nBits`-only. Decided 2026-07-28.**

`GetBlockProof` ([`src/chain.cpp:126`](../../../../../src/chain.cpp#L126)) stays exactly as
inherited: a block's chainwork contribution is `2^256 / (target + 1)`, derived from `nBits` and
nothing else. `nMajorWorkCtxSize` does **not** weight it, and `FindMostWorkChain` never consults
CTAM.

Why there is no per-block memory term:

- `nBits` is a per-attempt success probability, so a single header *does* carry enough information
  to state its own expected cost. `nMajorWorkCtxSize` prices how expensive an attempt is, not how
  many were made — there is nothing in one block to approximate or correct against. Any per-block
  conversion would be an invented normalization constant between joules and bytes, and it would sit
  on the chain-selection path, where it is precisely the wrong place to be arguing about units.
- Memory is priced **per epoch, in aggregate**, and needs no chainwork term to do it (what should
  *trigger* a memory step is a separate question — open item 2). Raising
  the exponent by 1 or 2 steps makes every attempt 2× / 4× more expensive, so the network's
  effective throughput falls by that factor. Blocks slow down, and the next energy retarget observes
  exactly that — averaged across the whole period, over every miner at once. The memory dial is
  already fully expressed in the timing that `nBits` reads; adding a per-miner term on top would
  count it twice.

Consequences:

- Both dials are consensus-determined from the parent chain, so a miner has no freedom to pick
  either one and no way to buy chainwork with a memory choice.
- Two competing branches *can* disagree on week parity — parity comes from parent MTP, and the
  branches' MTPs can fall on opposite sides of a week boundary — so one branch retargets energy
  while the other freezes it. Chain selection still compares `nBits`-derived work only, and the
  gap between them is bounded by the same 4× clamp. This is what reorg test 1 (parity divergence)
  pins, and reorg test 6 asserts the `nBits`-only rule directly.

## 6. Open items

1. **Resize orchestration** — the exact node↔CTAM sequence when `nMajorWorkCtxSize` changes
   (grow via `minranseed.blob`; shrink undefined), including reorgs across a retarget boundary
   (CTAM trunk rewind interacts with context size).
2. **What signal drives the memory dial** — *raised 2026-07-28, undecided.* Today it reads block
   timing, the same observable as `nBits`. Write `D` for expected attempts per block
   (`2^256/(target+1)`, i.e. `GetBlockProof`), `m` for the exponent, `R` for the network's raw
   capability. An attempt costs ∝ `2^m`, so block time is `D·2^m / R` and both retargets are
   solving the same equation:

   ```text
   log2(D) + m = log2(R · spacing)  ≡  S
   ```

   **Block timing pins the sum `S` and carries no information about the split** between the two
   dials — every split yields the same interval. Two consequences:

   - *Smooth growth*: each energy week corrects that period's drift, so the memory week that
     follows measures an already-corrected interval, lands in the `delta = 0` dead zone (§2), and
     `m` never leaves `27`. The second dimension is inert in exactly the case it exists for.
   - *Shocks*: a ≥2× move that happens to land inside a memory week and complete within one period
     shifts `m` permanently. The split is therefore a random walk driven by shock timing, not a
     policy.

   The useful half: a memory step is a **pure transfer at constant block time** — raise `m` by 2
   with `R` unchanged and blocks run 4× slow until the next energy week loosens `nBits` by 4×,
   leaving `S` untouched. So the memory dial *can* be driven by policy without endangering interval
   stability. Candidate rule: drive it off cumulative energy growth, the signal that survives —
   `g = log2(D_now) - log2(D_at_previous_memory_adjustment)` (a deterministic ancestor lookup, no
   new header field, no accumulator), `delta = clamp(trunc(g / k), -2, +2)`. The loop self-limits,
   since each memory step loosens energy and shrinks `g`; the fixed point sends `1/(k+1)` of all
   long-run growth to memory. `k` should be large — `m = 35` is already 32 GiB that every node and
   miner must hold, and RAM capacity grows far slower than hash capability.

   Sub-questions this drags in: whether the per-adjustment clamp should be **±1 rather than ±2**
   (±2 quadruples every node's context in one week, with a full `minranseed.blob` regrow behind it
   — see item 1), and whether "no consensus ceiling"
   ([pow-retarget-diff-tests.md](pow-retarget-diff-tests.md) Q1) survives a rule under which `m`
   rises by construction.

   **Simulated in [model/](model/).** Two results bear on this item.

   *On whether a replacement is needed:* the simple alternating controller **converges**
   ([02-convergence.ipynb](model/02-convergence.ipynb)). Constant capacity, sudden 2×/4× swings
   in both directions at every phase of the fortnight, ten years of gradual growth, miner
   drop-out of up to 50% per step, and two years of repeated alternating disturbances all return
   to 10-minute blocks. There is no persistent oscillation — zero sign changes in the memory
   exponent across 60 runs — and no unrecoverable state. Nothing in the stability results argues
   for a growth allocator; that case would have to be made on policy grounds.

   *On what the candidate rule would cost:* the argument above holds `R` fixed while `m` moves,
   but `m` is an admission threshold, so `R` is a function of `m`. Modelling that
   ([00](model/00-memory-difficulty-model.ipynb), [01](model/01-scenarios.ipynb)) confirms the
   inertness claims quantitatively — the dead zone sits 15σ from anything a steady chain
   observes, and the dial first fires at ~10^10× annual capability growth — and confirms the
   `1/(k+1)` fixed point. But it reverses the guidance on `k`, which is not a safety margin but
   a ratio of two hardware trends with a target value near 1.5–4; the correct constant is a
   forecast of the DRAM industry.

   *What the simulation does recommend*, from both directions independently: **`delta ∈ {-1, 0,
   +1}`** (a `+2` step with 50% miner drop-out throws the chain to 4× slow and needs two energy
   retargets to undo; `+1` stays within 7% of target), and separately, that a memory dial pinned
   at the floor should not consume its retarget boundary — that is a cadence problem `±1` does
   not fix. See [model/README.md](model/README.md).

3. **First-week parity** — whether activation forces week 1 to be an energy-adjustment week
   (pin `dual_pow_epoch` accordingly). Deployment choice. Today every network already pins
   `dual_pow_epoch` to its own genesis time with the comment *"week one adjusts energy"*
   ([`src/kernel/chainparams.cpp:155`](../../../../../src/kernel/chainparams.cpp#L155)), and §5.1's
   pre-epoch rule makes that hold for anything at or before the epoch; what is open is whether
   activation *guarantees* it rather than inheriting it from a genesis timestamp.
