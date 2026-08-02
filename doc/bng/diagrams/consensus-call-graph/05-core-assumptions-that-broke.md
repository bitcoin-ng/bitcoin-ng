# 5. Core assumptions that no longer hold

A checklist for reading inherited code. Each row is a Bitcoin Core idiom that is
load-bearing upstream and false here, with what replaced it.

| # | Core assumption | BNG reality | Replacement |
|---|---|---|---|
| 1 | `hash(header)` is the proof | it is only the **name** | CTA-SHA256 digest from CTAM ([02](02-identity-vs-work.md)) |
| 2 | PoW is a pure function of 80 bytes | it depends on CTAM branch state | `CtamMiningBackend::VerifyHeader` |
| 3 | PoW check is a `bool` | three-valued | `CtamVerificationStatus` |
| 4 | "PoW failed" ⇒ ban the peer | may be *our* state that is wrong | `state.Error()` bypasses `MaybePunishNodeForBlock` |
| 5 | difficulty is `nBits` | a 3-tuple, two of which retarget on alternating weeks | `WorkRequirements` |
| 6 | chainwork is a function of `nBits` | `attempts << (ctx − 27)` | `GetBlockProof` vs `GetBlockEnergyProof` |
| 7 | the requirement is a function of height | branch-period-constant, not height-determined | boundary-ancestor check in `GetBranchPeriodWorkRequirementsForHeaderBatch` |
| 8 | PoW can be rechecked while loading the index | no tip, no backend, no trunk in that loop | `RecheckRecentBlockProofs` at startup |
| 9 | `CheckBlockHeader` checks PoW | it checks size and dial bounds only | `ContextualCheckBlockHeader` |
| 10 | header is 80 bytes | 119 (`BNG_HEADER_V2_SIZE`) | `"bad-header-size"` is now a consensus check |

### 1–2 in one snippet

Core:

```cpp
if (fCheckPOW && !CheckProofOfWork(block.GetHash(), block.nBits, consensusParams))
    return state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER, "high-hash", "proof of work failed");
```

BNG, same rule, spread across three layers:

```cpp
// L2: derive
const WorkRequirements expected{ExpectedWorkRequirements(pindexPrev, block, consensusParams)};
// L1: bind
if (block.nBits != expected.nBits) return state.Invalid(..., "bad-diffbits", ...);
if (block.nMajorWorkCtxSize != expected.nMajorWorkCtxSize) return state.Invalid(..., "bad-ctam-major", ...);
// L3: prove
const node::CtamVerificationResult ctam_result{CheckCtamProofOfWork(block, expected, pindexPrev, chainman)};
// L1 again, inside VerifyHeaderOnce, once the digest exists:
if (!CheckHeaderProofOfWork(header, expected, uint256{result.digest}, params)) { ... }
```

### 7 stated precisely

> The tuple changes **only at a retarget boundary** (plus `nBits` per block on
> `fPowAllowMinDifficultyBlocks` networks during an ENERGY week). It is
> reusable from `ActiveChain().Tip()` when the candidate batch is strictly
> inside the tip's period *and* its known first parent shares the tip's
> period-boundary ancestor.
>
> Two claims to avoid: "the tuple always needs the candidate's immediate
> parent" (false — descendants sharing a known boundary reuse one tuple), and
> "the active tip is authoritative because the heights share a numbered period"
> (false — two forks can cross the same boundary through different blocks).

---

## Open questions

Things this map surfaced that are worth a decision. Stated as questions, not
verdicts — none of these has been run against a node.

### Q1 — `assert(pindexLast)` after a CTAM cannot-tell

`ProcessHeadersMessage()`:

```cpp
const CBlockIndex *pindexLast = nullptr;
...
BlockValidationState state;
const bool processed{m_chainman.ProcessNewBlockHeaders(headers, /*min_pow_checked=*/true, state, &pindexLast)};
if (!processed) {
    if (state.IsInvalid()) {
        MaybePunishNodeForBlock(pfrom.GetId(), state, via_compact_block, "invalid header received");
        return;
    }
}
assert(pindexLast);
```

The `return` is inside `if (state.IsInvalid())`. A CTAM cannot-tell sets
`state.Error(...)`, which is `MODE_ERROR`, so `IsInvalid()` is false and control
falls through to the assert:

```cpp
case node::CtamVerificationStatus::BACKEND_UNAVAILABLE:
    return state.Error("ctam-unavailable: " + ctam_result.detail);
```

`ProcessNewBlockHeaders()` only writes `*ppindex` for headers it accepted:

```cpp
for (const CBlockHeader& header : headers) {
    CBlockIndex *pindex = nullptr;
    bool accepted{AcceptBlockHeader(header, state, &pindex, min_pow_checked)};
    CheckBlockIndex();
    if (!accepted) { return false; }
    if (ppindex) { *ppindex = pindex; }
}
```

So if the **first** header of a batch returns a cannot-tell — daemon down, trunk
moved twice, rewind runway exhausted — `pindexLast` is still `nullptr` at the
assert. Upstream Core never reaches this state because its only non-invalid
`false` return is unreachable there.

Question: should the fall-through be `if (!processed) { ... return; }`
unconditionally, with the cannot-tell logged and the batch dropped (peer
untouched, matching the S3 cannot-tell policy)?

### Q2 — the memory dial during presync

`HeadersSyncState` accumulates claimed work with the full two-dimensional
`GetBlockProof`:

```cpp
m_current_chain_work += GetBlockProof(CBlockIndex(current));
```

but the only difficulty-transition rule available to it constrains the energy
dial:

```cpp
if (!PermittedDifficultyTransition(m_consensus_params, next_height,
            m_last_header_received.nBits, current.nBits)) { ... return false; }
```

During IBD presync the batch's parent is normally not in our index and the
claimed heights are far past our tip's period, so S2 yields no tuple and S3
degrades to `DeriveTarget(header.nBits, ...)` — which says nothing about
`nMajorWorkCtxSize`. `GetBlockProof` clamps out-of-range dials to zero, so the
exposure is bounded at the consensus maximum:

```
claimed ctx = 63  →  shift = 36  →  2^36 × inflation of claimed work per header
```

That is enough to carry a low-work chain past `minimum_chain_work` and into
REDOWNLOAD, where `ContextualCheckBlockHeader` then rejects it with
`"bad-ctam-major"`. So the question is not soundness but cost: is the presync
phase supposed to have a memory-dial analogue of
`PermittedDifficultyTransition` (the dial moves by at most ±1 per retarget
period, so the rule would be simple), or is the REDOWNLOAD backstop considered
sufficient?

### Q3 — `fCheckPOW` is now a vestigial parameter

```cpp
static bool CheckBlockHeader(const CBlockHeader& block, BlockValidationState& state,
                             const Consensus::Params& /*consensusParams*/, bool /*fCheckPOW*/ = true)
```

Both parameters unnamed. Callers still pass it (`CheckBlock`, `TestBlockValidity`
via `check_pow`), and in `ContextualCheckBlockHeader` a *different* `fCheckPOW`
does still gate the CTAM call. Two parameters with the same name, one dead and
one live, on adjacent functions in the same file — worth either renaming or
removing the dead one.

### Q4 — where is the claimed-height prefilter actually load-bearing?

`GetClaimedPeriodWorkRequirementsForHeaderBatch` only fires when
`chain_start_header == nullptr` *and* the claimed first height lands strictly
inside the active tip's current period. That is a narrow window: a batch we
cannot connect, claiming to be inside the period we are already at. Worth
measuring how often it fires against a real network before treating it as a
meaningful anti-DoS layer — its documented value is "reject invented difficulty
claims cheaply", and the fallback (`DeriveTarget` only) covers everything else.

---

## Claims that should not be repeated

- **"2000 daemon round-trips per HEADERS message is prohibitive."** Asserted,
  never measured. The retained-branch chain in `VerifyHeaderOnce` makes an
  ordered batch one extending branch, and branch create+rewind is cheap. Do not
  argue from round-trip cost without a benchmark.
- **"GIP-0003 switches hash algorithms / lanes."** There is no algorithm
  switching. Every BNG block is proved by CTA-SHA256 via CTAM, always. GIP-0003
  is about which of two *cost dials* retargets each week. Documents using
  "lanes" or `nMemBits` are stale;
  `doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/README.md` is retained
  for provenance only.
