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
  4× bound maps to **±2 exponent steps** per period (`log2(4) = 2`): derive the desired change
  from the identically clamped timespan ratio, convert to an exponent delta, clamp to `[-2, +2]`,
  floor at `27`. This is the exact image of Bitcoin Core's clamp under `log2` — same rule,
  different representation.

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

## 5. Open items

1. **Energy gating decision** — restrict the existing `nBits` recompute to odd weeks (the GIP
   text), or leave it continuous and only add the memory schedule. Decide explicitly before
   coding; the plan above assumes week-gated.
2. **Resize orchestration** — the exact node↔CTAM sequence when `nMajorWorkCtxSize` changes
   (grow via `minranseed.blob`; shrink undefined), including reorgs across a retarget boundary
   (CTAM trunk rewind interacts with context size).
3. **Chainwork weighting** — chainwork derives from `nBits` today; should a larger
   `nMajorWorkCtxSize` also weight `GetBlockProof` (each attempt is costlier)? Not needed for the
   retarget work; decide before any mainnet activation.
4. **First-week parity** — whether activation forces week 1 to be an energy-adjustment week
   (pin `dual_pow_epoch` accordingly). Deployment choice.
