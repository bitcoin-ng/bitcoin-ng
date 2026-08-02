# 4. API layers — what each function is allowed to touch

The consensus code sorts into four levels by *what state a call needs*. This is
the axis that matters when reading it: it tells you what a function can be
reused for, what lock it needs, and what its failure means.

```
L3  CTAM state        needs a daemon round-trip      may answer "cannot tell"
L2  block index       needs cs_main + CBlockIndex     answer is branch-relative
L1  trusted tuple     pure, but needs an L2 input     pure predicate
L0  numbers           pure                            pure predicate
```

Calls go **downwards only**. An L1 function never reaches for the index; an L0
function never learns there is a chain.

---

## L0 — pure numeric

| function | file | note |
|---|---|---|
| `DeriveTarget(nBits, pow_limit)` | pow.cpp | `nullopt` on negative / zero / overflow / above limit |
| `CheckProofOfWorkImpl(hash, nBits, params)` | pow.cpp | Core's comparison, unchanged |
| `CheckProofOfWork(hash, nBits, params)` | pow.cpp | as above + the fuzz-determinism bypass |
| `PermittedDifficultyTransition(params, height, old, new)` | pow.cpp | energy dial only; `true` on min-difficulty nets |
| `CalculateNextWorkRequired(pindexLast, firstTime, params)` | pow.cpp | reads one index for `nBits`/`nHeight`, no ancestry walk |
| `GetBlockEnergyProof` / `GetBlockProof` | chain.cpp | must tolerate unvalidated dummy indices |
| `DigestMeetsTarget(digest, bits)` | ctam_miner.cpp | daemon-side stop condition's counterpart |

`CalculateNextWorkRequired` is the one BNG had to widen, because BNG's `powLimit`
can be much larger than Core's:

```cpp
// src/pow.cpp
// Retarget arithmetic is historically done in 256-bit and relies on the
// powLimit being low enough to avoid overflow. BNG can use a much larger
// powLimit (e.g. to allow a very easy genesis), so compute using wider
// arithmetic when needed.
if (bnNew.bits() > 224) {
    bnNew = MulDiv(bnNew, actual_timespan, target_timespan);   // boost::multiprecision::cpp_int
} else {
    bnNew *= actual_timespan;
    bnNew /= target_timespan;
}
```

The same widening appears in `PermittedDifficultyTransition`.

---

## L1 — pure, over a trusted tuple

The layer that did not exist in Core. Everything here takes a
`WorkRequirements` it did not compute:

```cpp
// src/pow.h
struct WorkRequirements {
    uint32_t nBits;
    uint16_t nMajorWorkCtxSize;
    uint8_t  nMinorWorkRounds;
};
```

| function | what it proves |
|---|---|
| `CheckHeaderProofOfWork(header, expected, params)` | every work field equals the trusted value, and the target is usable. **No digest.** |
| `CheckHeaderProofOfWork(header, expected, work_hash, params)` | the above, plus the digest meets the target derived from `expected.nBits` |
| `HasValidProofOfWork(headers, expected, params)` | the 2-arg overload over a batch |
| `BuildCtamDifficulty(expected)` | tuple → daemon wire format |

```cpp
// src/pow.h — the doc comment is the contract
/**
 * Header-only half of the complete proof check.
 *
 * Bind every peer-supplied work field to a trusted period requirement and
 * reject an unusable energy target. This is pure and deliberately does not
 * claim to have checked a CTA-SHA256 digest.
 */
```

The two overloads are the layer boundary made explicit: the cheap one is safe to
run on anything from the wire; the expensive one requires an L3 result as an
argument, and so cannot be called by accident.

---

## L2 — reads the block index

Needs `cs_main` and a `CBlockIndex*`. The answers are **branch-relative**: the
same height on two forks can give different results.

| function | input it derives from |
|---|---|
| `GetDualPowAdjustment(pindexPrev, params)` | parent's median time past |
| `GetNextWorkRequired(pindexLast, pblock, params)` | dial schedule, retarget window, min-difficulty rule |
| `GetNextCtamMajor(pindexPrev, params)` | dial schedule, retarget window |
| `GetNextWorkRequirements(pindexPrev, pblock, params)` | the two above + the fixed rounds constant |
| `ExpectedWorkRequirements(pindexPrev, block, params)` | the above + `-ctamtestdiffbits` |
| `GetBranchPeriodWorkRequirementsForHeaderBatch(...)` | active tip + first parent's boundary ancestry |
| `GetClaimedPeriodWorkRequirementsForHeaderBatch(...)` | active tip + an attacker-chosen claimed height |
| `CalculateClaimedHeadersWork(headers)` | nothing trusted — pricing only |

`ExpectedWorkRequirements` is the funnel, and the reason it exists is drift
prevention:

```cpp
//! Every path that needs the expected tuple goes through here, so the startup
//! recheck cannot drift from what ContextualCheckBlockHeader enforced when the
//! same block was first accepted.
```

Its two callers are exactly `ContextualCheckBlockHeader()` and
`RecheckRecentBlockProofs()`.

Note the one L2 function whose result is explicitly *not* trusted:

```cpp
// src/pow.h — GetClaimedPeriodWorkRequirementsForHeaderBatch
//  - `claimed_first_height` is attacker-chosen across the whole uint32_t range.
//    No caller may size an allocation, reservation or loop bound from it.
//  - A pass proves nothing new. ContextualCheckBlockHeader still runs the full
//    check against the real tuple, including the CTA-SHA256 replay.
//  - ... a caller must NOT punish the peer for a failure here ...
```

The `trusted` bit that travels with it:

```cpp
// src/net_processing.cpp — HeaderBatchWorkRequirements{*claimed, /*trusted=*/false}
if (expected != nullptr && !expected->trusted) {
    LogDebug(BCLog::NET, "header batch failed the claimed-height work prefilter, ignoring (peer=%d)\n", peer.m_id);
    return false;
}
Misbehaving(peer, "header with invalid proof of work");
```

---

## L3 — CTAM state

| function | layer notes |
|---|---|
| `CheckCtamProofOfWork(block, expected, pindexPrev, chainman)` | validation.cpp anon namespace; `EXCLUSIVE_LOCKS_REQUIRED(cs_main)` |
| `CtamMiningBackend::VerifyHeader(...)` | retries `VerifyHeaderOnce` once on `TRUNK_MOVED` |
| `CtamMiningBackend::VerifyHeaderOnce(...)` | creates/rewinds/deletes CTAM branches; never commits |
| `CtamMiningBackend::SolveHeader(...)` | mining; **does** commit the trunk |
| `RecheckRecentBlockProofs(chainman, nblocks)` | startup batch; `LOCKS_EXCLUDED(cs_main)`, takes it internally |

Return type is not `bool`:

```cpp
enum class CtamVerificationStatus {
    VALID,
    INVALID_HEADER,          // proof of misbehaviour
    BRANCH_STATE_MISMATCH,   // cannot tell
    TRUNK_MOVED,             // cannot tell
    BACKEND_UNAVAILABLE,     // cannot tell
};

struct CtamVerificationResult {
    CtamVerificationStatus status;
    std::string problem_code;
    std::string detail;
    explicit operator bool() const { return status == CtamVerificationStatus::VALID; }
};
```

The `explicit operator bool()` is a convenience, not the contract — collapsing
this to a bool at a call site is how a cannot-tell turns into a ban.

### Lock ordering

Three mutexes, and the invariant that keeps them acyclic:

```cpp
// src/node/ctam_miner.h
//! Lock-ordering invariant: validation may hold cs_main and then the
//! verification-generation mutex, but never takes this trunk mutex.
//! Reconciliation may take this mutex and briefly inspect immutable block
//! index ancestry under cs_main. The paths therefore never form a
//! cs_main -> trunk-mutex edge.
Mutex& GetCtamTrunkMutex();

//! Serializes branch-based header verification against ordinary async
//! connect commits. A commit first crosses cs_main and then takes this mutex;
//! ProcessNewBlockHeaders holds cs_main across its batch, so a commit cannot
//! clear CTAM's branch registry between two headers in one ordered run.
Mutex& GetCtamVerificationGenerationMutex();
```

```
verification path:   cs_main → GetCtamVerificationGenerationMutex()
mining / reconcile:  GetCtamTrunkMutex() → (brief cs_main read)
                     ─────────────────────────────────────────────
                     no cs_main → trunk-mutex edge, so no cycle
```

And the reason verification is allowed under `cs_main` at all:

```cpp
// src/node/ctam_miner.cpp — VerifyHeaderOnce()
// Header verification owns only disposable branches. It never resizes or
// commits the live trunk, so it is safe under cs_main and does not take
// GetCtamTrunkMutex(). POST /branches' paired precondition makes a
// concurrent tip movement a typed, fail-closed tip-mismatch.
```

See also the sibling analysis in
[../lock-analysis/](../lock-analysis/).


---


A **daemon round trip** here simply means:

> `bitcoind` must send a request to the separate CTAM server process, wait for CTAM to inspect/modify its state, and receive a response.

In your architecture:

```text
Bitcoin validation code
        |
        | REST/gRPC request
        v
CTAM daemon
        |
        | response
        v
Bitcoin validation code continues
```

For example:

```cpp
auto result = ctam_backend.VerifyHeader(header, expected, parent);
```

may internally cause communication resembling:

```text
bitcoind → CTAM: create verification branch for parent state
CTAM     → bitcoind: branch created

bitcoind → CTAM: replay CTA-SHA256 / verify header
CTAM     → bitcoind: VALID or mismatch

bitcoind → CTAM: delete temporary branch
CTAM     → bitcoind: deleted
```

So, strictly speaking, `VerifyHeaderOnce()` may involve **several network/API round trips**, not exactly one.

## Why L3 is different

L0–L2 can be answered using data already inside the Bitcoin process:

```text
L0: integers and hashes
L1: supplied WorkRequirements tuple
L2: CBlockIndex and chain ancestry
```

L3 cannot be answered from Bitcoin Core’s memory alone because the relevant transformation state exists inside CTAM:

```text
L3: “Does this CTA-SHA256 result match CTAM state derived from this parent?”
```

Bitcoin Core therefore must ask CTAM.

That introduces failure cases unrelated to whether the header is valid:

```text
CTAM unavailable
request timeout
CTAM trunk changed concurrently
requested parent state is missing
branch generation no longer matches
serialization or transport failure
```

These mean:

> “The node could not determine validity.”

They do **not** mean:

> “The peer sent an invalid header.”

That is why this distinction matters:

```cpp
INVALID_HEADER
```

can establish peer misbehaviour, while:

```cpp
BACKEND_UNAVAILABLE
TRUNK_MOVED
BRANCH_STATE_MISMATCH
```

must not automatically lead to banning the peer.

## The phrase is slightly sloppy

I would replace:

```text
L3 CTAM state needs a daemon round-trip
```

with:

```text
L3  CTAM state   requires synchronous IPC with the CTAM service;
                 verification may require multiple API requests
```

Or even more plainly:

```text
L3  external CTAM state   cannot be checked inside bitcoind alone
```

“Round trip” describes the transport interaction, not a consensus round, hashing round, mining round, or retarget period. It just means **request goes out, response comes back**.