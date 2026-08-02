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

**Implementation status (2026-07-28): complete.** The alternating retarget rules, exact
`{-1, 0, +1}` memory controller, contextual enforcement, CTAM 0.5 branch client, branch-only
header verification, mining cancellation/resize barrier, tip/reorg reconciliation, persistence
checks, and functional coverage described here are implemented. The detailed completion record
and the one intentionally unsupported topology (a simultaneous assumeutxo background chainstate
sharing one CTAM daemon) are in [`reorg-todo.md`](reorg-todo.md).

---

## 1. Implemented state

Every block is mined and validated the same way: CTA-SHA256 (`csha256`) over the canonical
119-byte header, executed by the CTAM server.

- **Header** ([`src/primitives/block.h`](../../../../../src/primitives/block.h)) — 119 bytes,
  carrying both difficulty values plus the fixed minor rounds:
  - `nBits` (u32 compact) — energy difficulty: the target the header digest must meet
    (*how many attempts* a block costs).
  - `nMajorWorkCtxSize` (u16) — memory difficulty: the CTAM `context_size` exponent
    (*how expensive each attempt is*). Floor `BNG_MAJOR_WORK_CTX_SIZE_DEFAULT = 27` (~16 MiB).
  - `nMinorWorkRounds` (u8) — CTA-SHA256 rounds, consensus-fixed `16`.
  - `nHeight` (u32) — the block's own absolute height, a *claim* checked against the connected
    parent's (`bad-height`) and never used in place of it
    ([add-block-height-into-header.md](add-block-height-into-header.md)).
- **Mining** — `src/node/ctam_miner.cpp` drives CTAM's `/mining` job API through
  [`src/crypto/ctam_client.{h,cpp}`](../../../../../src/crypto/ctam_client.h); job difficulty is
  read from the template header fields ([`src/node/ctam_miner.cpp:122`](../../../../../src/node/ctam_miner.cpp#L122)).
- **Validation** — `CheckCtamProofOfWork` ([`src/validation.cpp`](../../../../../src/validation.cpp))
  uses the node-owned CTAM backend to replay the digest and compare it against the `nBits` target
  at the memory cost demanded by the header. It reports invalid proof, branch state mismatch,
  trunk movement and backend unavailability separately; only an invalid digest is cached as a
  consensus-invalid header. The legacy SHA256d check runs only when CTAM validation is disabled —
  test scaffolding, not consensus.
- **Energy difficulty is dynamic and enforced.** The template sets
  `nBits = GetNextWorkRequired(...)` ([`src/node/miner.cpp:181`](../../../../../src/node/miner.cpp#L181));
  `ContextualCheckBlockHeader` rejects `bad-diffbits` on mismatch
  ([`src/validation.cpp`](../../../../../src/validation.cpp)). Its recompute events are gated by
  the parent-MTP week parity described below.
- **Memory difficulty is dynamic and enforced.** The template uses `GetNextCtamMajor(...)`;
  contextual validation rejects any mismatch as `bad-ctam-major`, in addition to retaining the
  absolute floor check.
- **RPC** — `getblockheader` already exposes `bits`, `major_work_ctx_size`, `minor_work_rounds`
  ([`src/rpc/blockchain.cpp:170`](../../../../../src/rpc/blockchain.cpp#L170)).
- **CTAM state** — production waits for the CTAM trunk to match the active parent and applies an
  ordered resize before mining. Validation never mutates the trunk: it evaluates headers on
  retained CTAM branches, including off-tip parents and ordered header batches.

## 2. What GIP-0003 implements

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

Both adjustments use the **same observed-timespan clamp as inherited Bitcoin Core**
([`src/pow.cpp:86`](../../../../../src/pow.cpp#L86)):
`[nPowTargetTimespan/4, nPowTargetTimespan*4]`.

- **Energy**: reuse `CalculateNextWorkRequired` verbatim. The only change is *when* it runs
  (odd-week period boundaries) — the formula, clamp, and `powLimit` handling stay untouched, so
  energy difficulty moves at most 4× per period.
- **Memory**: `nMajorWorkCtxSize` is a base-2 exponent (difficulty ≈ `2^ctx_size`), so the same
  clamped timespan is quantized to whole exponent steps, then capped to the KISS range
  **`{-1, 0, +1}`** and floored at `27`
  ([`GetNextCtamMajor`, `src/pow.cpp:107`](../../../../../src/pow.cpp#L107)). With
  `T = nPowTargetTimespan` and `r = clamp(actual, T/4, 4T) / T`, the rule is
  **`delta = clamp(trunc(-log2 r), -1, +1)`** — count only *complete* factor-of-2 deviations,
  round toward zero, and move memory cost by at most 2×:

  | `r` | blocks are | `delta` | memory cost |
  |---|---|---|---|
  | `r ≤ 1/2` | ≥2× too fast | **+1** | ×2 |
  | `1/2 < r < 2` | within 2× either way | **0** | unchanged |
  | `r ≥ 2` | ≥2× too slow | **−1** | ÷2 |

  The middle row has no counterpart in Bitcoin Core: `nBits` at `r = 1.5` loosens by exactly
  1.5×, while memory has a **factor-4 dead zone** in which it does not move at all. The outer
  Bitcoin clamp still bounds the input, but the KISS cap deliberately halves the largest memory
  transition from 4× to 2×. The dead zone is the point, not a side effect: the memory dial reacts
  to gross moves and ignores drift.

## 3. Implemented code changes

| Surface | Change |
|---|---|
| `src/consensus/params.h`, `src/kernel/chainparams.cpp` | Add `dual_pow_epoch`, `week_seconds`, per-network values; regtest overrides (short weeks, short retarget interval, retargeting enabled). |
| `src/pow.{h,cpp}` | Add week-parity helper (`parent_mtp` → which difficulty adjusts). Add `GetNextCtamMajor(pindexPrev, params)` implementing the §2 memory rule. Gate `GetNextWorkRequired`'s recompute events to odd weeks (carry-forward otherwise). |
| `src/node/miner.cpp` | Replace the hardcoded `nMajorWorkCtxSize = BNG_MAJOR_WORK_CTX_SIZE_DEFAULT` with `GetNextCtamMajor(...)` (line 183). `nBits` wiring already correct. |
| `src/validation.cpp` | In `ContextualCheckBlockHeader`, next to `bad-diffbits`: reject `bad-ctam-major` when `block.nMajorWorkCtxSize != GetNextCtamMajor(...)`. Keep the existing floor check. **Without this the memory retarget is unenforceable** (today any value ≥ 27 passes). |
| `src/crypto/ctam_client.{h,cpp}` | Implement the CTAM 0.5 branch lifecycle and three-call rewind; full live/backing/runway status; reset/state/save/load persistence; `clone_from`; full-width identifiers; typed problem codes; idempotent transport retry; and segmented fast-forward with explicit epoch boundaries, a 16-block cap and a per-block near-tip tail. |
| `src/node/context.h`, `src/validation.{h,cpp}` | Own one CTAM backend/client per node and route consensus validation through it. Preserve typed invalid-header, branch-state, trunk-moved and backend-unavailable outcomes. |
| `src/node/ctam_miner.{h,cpp}` | Verify exclusively on branches; retain ordered header lineages; send paired trunk-generation preconditions; rebuild once after a typed tip mismatch; cancel stale mining jobs; require a prepared trunk and persisted, transition-consuming winner commits. |
| `src/node/ctam_sync.{h,cpp}` | Reuse the node-owned client; follow committed tip movement, prepare the next child context at the producer barrier, atomically pivot reorgs, fall back to reset plus ordered segmented replay beyond the live runway, and use the same branch-aware reconciler for startup and lazy runtime repair. |
| CTAM resize orchestration | When a retarget moves `nMajorWorkCtxSize` **either way**, BNG calls `POST /admin/context-size` before the first block of the new period is mined — grow reseeds from `minrndseed.blob` (README §4, GIP-0004 `protocol-extension.md`); shrink lowers the logical limit and leaves reclamation to CTAM (§5.4). Verification never resizes. |
| RPC | Declare the complete BNG `getblocktemplate` result schema, including CTAM header layout metadata; drain queued tip movement and reconcile CTAM before `getblocktemplate` / `generate*` build a template. |
| Functional harness | Encode regtest fixtures with BNG's `bngr` HRP; allocate a deterministic CTAM port and persistent state directory per node; copy warmed CTAM state with the cached chain; preserve daemon URLs across node restarts. |

## 4. Tests

Coverage is split deliberately:

- `src/test/pow_tests.cpp` pins parent-MTP parity, inactive-dial carry-forward, every memory
  dead-zone boundary, the ±1 extremes, `nBits`-only chainwork and most-work candidate ordering
  independent of CTAM memory.
- `src/test/bng/ctam_miner_tests.cpp` pins the CTAM 0.5 client route/DTO contract, mixed-size
  three-call rewind, stable error codes and validation taxonomy, branch-only verification,
  off-tip parent rewind, ordered retained-header lineages, fail-closed rewind response metadata,
  paired trunk-generation preconditions, bounded tip-mismatch rebuild, genesis zero-state
  mapping, forbidden-mutation invariants, tip-change job cancellation, ordered shrink/regrow
  replay, epoch/16-block/granular-tail fast-forward segmentation, paired snapshot-state load
  preconditions, transition consumption, job/commit behaviour and persistence lag.
- `test/functional/feature_dual_pow.py` crosses both alternating weeks, rejects invalid energy and
  memory values, grows, shrinks and regrows the live context, restarts with a prepared resize,
  crosses repeated mixed-size rewind boundaries, and exercises deep reset/replay.
- `test/functional/ctam_node_isolation.py` runs three independent daemons through fresh header
  sync, retained branch lineages, producer-barrier repair of an unsubmitted mined winner, a
  competing-fork replacement pivot and sequential mining.
- `test/functional/feature_framework_unit_tests.py` pins the BNG regtest HRP and address fixtures.
  Cached-chain generic tests cover cache construction, restart persistence and independent CTAM
  provisioning for one- and two-node topologies.
- `validation_block_tests` and `interfaces_tests` route their branch and active-chain setup through
  production `EnsureCtamAlignedTo`; there is no test-owned replay/rewind implementation.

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
  bounded by 4× / ±1 step each time). Accepted: it self-corrects, since the dial that is moving is
  the one being pushed back toward schedule. Regtest deliberately runs two periods per week
  (`nPowTargetTimespan = 2400`, `dual_pow_week_seconds = 4800`) so a boundary is always reachable
  inside a test's week.
- `PermittedDifficultyTransition` needs no change: a carry-forward at an interval height is
  always inside the permitted band, and off-interval it is exact equality.

### 5.2 Chainwork — **both dials. Decided 2026-08-02, superseding the `nBits`-only rule of 2026-07-28.**

`GetBlockProof` ([`src/chain.cpp`](../../../../../src/chain.cpp)) prices *attempts × cost per
attempt*:

```
attempts << (nMajorWorkCtxSize − BNG_MAJOR_WORK_CTX_SIZE_DEFAULT)
```

A `+1` memory step doubles the block's chainwork contribution. At the floor the shift is zero and
the value is bit-for-bit what Bitcoin Core would compute, so every existing chainwork constant
stays valid until the dial actually moves. The full specification, including why the normalisation
base must be a compile-time constant rather than a chain-wide minimum, is
[fast-forward-vs-rewind-of-ctam-overlay.md §7](fast-forward-vs-rewind-of-ctam-overlay.md).

`FindMostWorkChain` still never consults CTAM: it compares `nChainWork`, and the memory factor
enters through the header field, not through daemon state.

#### What the superseded rule got wrong

The 2026-07-28 argument was that memory is priced *per epoch, in aggregate* — a `+1` step makes
every attempt 2× more expensive, throughput falls, blocks slow, and the next energy retarget reads
that from the timing — so a per-block memory term would count it twice.

The double-counting claim does not hold. The energy retarget moves `nBits` so that *blocks arrive
on schedule*; it does not restore the pre-step chainwork accrual rate, because it is a controller
over inter-block time, not over cost. After a `+1` step and the following energy retarget, blocks
cost twice as much to produce and accrue the same `nBits`-derived work as before. A branch that
legitimately ran at a lower memory dial could therefore outcompete one that cost strictly more to
produce. Chain selection's one job is to track cost; a rule that ignores half the cost function is
the worse failure.

The "invented normalization constant between joules and bytes" objection also mis-stated the
choice. The multiplier is not a units conversion: it is the *same* unit — expected attempts —
scaled by how many times more expensive one attempt became, which the protocol already defines
exactly as `2^Δexponent`.

#### Consequences that survive unchanged

- Both dials are consensus-determined from the parent chain, so a miner has no freedom to pick
  either one and no way to buy chainwork with a memory choice.
- Two competing branches *can* disagree on week parity — parity comes from parent MTP, and the
  branches' MTPs can fall on opposite sides of a week boundary — so one branch retargets energy
  while the other freezes it. The gap between their energy targets stays bounded by the same 4×
  clamp; the memory dials now also differ by at most one step per period, bounded the same way.

#### The trade being accepted

A miner already holding ample RAM now gains twice from a high memory dial: it evicts competitors
who cannot hold the context, *and* its blocks count double weight in chain selection. This is a
knowingly accepted centralisation pressure, argued in
[fast-forward-vs-rewind-of-ctam-overlay.md §7.5](fast-forward-vs-rewind-of-ctam-overlay.md). If it
proves too strong the lever is the exponent step cap (§5.3), not the chainwork formula.

### 5.3 Memory step range — **`{-1, 0, +1}`. Decided 2026-07-28.**

Use the KISS controller simulated in
[`02-convergence.ipynb`](model/02-convergence.ipynb): retain the existing observation window,
timespan thresholds, dead zone, cadence, and floor, but clamp each memory adjustment to one
exponent step in either direction. A retarget can therefore halve, preserve, or double the
per-attempt memory cost; it can never quarter or quadruple it in one step.

The convergence model found no stability benefit from the ±2 controller, while a `+2` step
combined with 50% miner drop-out produced a 4× block-time overshoot and needed two energy
retargets to recover. The ±1 controller kept that case within 7% of target. This decision changes
only the step range; it does not introduce growth accounting, accumulators, historical baselines,
or a new signal for the memory dial.

### 5.4 Decreasing `nMajorWorkCtxSize` — **BNG calls resize; CTAM owns the release. Decided 2026-07-28.**

BNG's entire responsibility is to make the call, proactively, at the memory-week boundary — the
same `POST /admin/context-size` / `EnsureContextSize` path as growth, before the epoch's first
block is hashed. Up and down are one code path. Shrink is a soft release: the logical limit drops
immediately, physical memory returns later on CTAM's schedule (journal eviction, branch deletion,
commit cleanup, reset). BNG never waits on, polls, or asserts on reclamation —
`backing_context_size` above the live size is the contract working, not a leak. The floor is
absolute: never below 27, a would-be step under it carries 27 forward, that memory week adjusts
nothing, and the boundary is not handed to the energy dial.

Two consequences worth stating outright:

- **The retarget block owns the transition.** Resize leaves the trunk naming the parent and
  `pending_context_resizes` at 1; the epoch's first block is hashed on a branch at the new size;
  its checkpointed commit consumes the transition. Verification must not consume one — no commit
  inside `ContextualCheckBlockHeader`.
- **Transitions apply in chain order, never bulk.** Shrink is lossy where grow is not: it discards
  logical bits, and a later grow refills them from `minrndseed.blob`. A block's CTAM state is a
  function of the ordered sizes along its ancestry, so `ReplayAndCommitRun`'s per-step resize is
  load-bearing.

### 5.5 Mining job lifecycle — **a tip change cancels; nothing else interrupts. Decided 2026-07-28.**

Mining always runs on a *branch*; resize acts on the live *trunk*. CTAM fails the overlap closed
with `409 mining-job-running` because the worker holds its base branch outside the branch map. But
the overlap is never a dilemma, because BNG needs a resize only when the next block's difficulty
changed, and that only happens when the tip moved — so a job that blocks a resize is a job whose
tip is already gone.

The rule is the ordinary miner rule, with no epoch-specific case:

> Tip moves → stop the job, take the new tip, set the difficulty it implies (resize if
> `nMajorWorkCtxSize` changed), start a fresh job. New mining always happens *after* the new
> difficulty is set.

Identical whether the tip moved because a peer's block arrived or because the chain crossed an
epoch boundary. All work in flight at that moment is work on a block that will never be accepted;
there is nothing to wait for and nothing worth preserving. BNG owns the cancellation — it is the
only party that knows the tip moved.

This also settles who may resize: the **tip-movement / template-build path** does, and the mining
call never resizes implicitly (as `impl-branch-managed-mining.md` § Step 6 already requires).
Difficulty is set first, mining starts second.

**And nothing else interrupts a job.** There is no third state to design for — a running job is in
exactly one of three conditions:

| Condition | Response |
|---|---|
| Tip moved | Cancel it. It is mining a block that can no longer be accepted. |
| Running and progressing (`GET /mining/{job_id}` reports `running`, `attempts` climbing) | **Let it finish.** Do not start a second job, do not disturb it. |
| Unresponsive — the daemon does not answer, or a job never reaches a terminal status | **A bug.** Fail loudly with the CTAM diagnostic; there is a backend fault to fix in its logs. |

So BNG does not restart mining for a better template, a fee bump, or a timer — only a tip change
does that. The daemon enforces the same thing from its side, returning `409` on `POST /mining`
while a job is running. A "stale job" that is neither cancelled nor progressing is not a state to
recover from gracefully; it is a zombie, and treating it as an expected condition would hide the
fault. Note when polling that `attempts` reconciles at 1024-nonce chunk boundaries, so a flat
reading across one short interval is not evidence of death — the liveness window must exceed a
chunk.

### 5.6 Where the live size may change — **three places, and verification is not one. Decided 2026-07-28.**

| Situation | Does BNG call resize? |
|---|---|
| Forward across an epoch boundary (mine or extend the tip at a new size) | **Yes** — the explicit call of §5.4, before the epoch's first block is hashed |
| Backward across one (rewind, reorg) | **No** — BNG asserts the tip and target sizes; CTAM reconstructs them from the journal and hands back a branch at the historical size |
| Verifying any header | **Never** — the branch owns its `context_size`; hashing happens there, on shared state that is never mutated |
| Full revalidation from nothing (reindex, or reconciliation that cannot reach the fork point) | **Yes, per epoch** — reset to the floor and fast-forward, applying each transition in chain order |

Verification resizing the live trunk was never a design, only an implementation shortcut. It is
also the answer to the old "resize thrash" worry: a resize is a consequence of the *tip* moving,
so its frequency is bounded by real tip changes at epoch boundaries, not by how many headers a
peer offers. The last row is the worst case and is deliberately the dumbest path — no cleverness,
just replay in order from a zero state.

### 5.7 Who may write the trunk — **committed tip movement only; the hook stays async. Decided 2026-07-28.**

Full record and work list: [`trunk-write-discipline.md`](trunk-write-discipline.md).

> The CTAM trunk is a mirror of BNG's active chain, written once per tip movement. The only paths
> that may mutate it are: committing a self-mined winner, connecting a block, disconnecting a block,
> and startup/repair reconciliation. Every other CTAM interaction runs on a branch and is discarded.

This generalises §5.6 from "verification never resizes" to "verification never writes" — no commit,
no resize, and no dependency on where the trunk is sitting. Verifying a header forks a branch,
rewinds it to the header's parent, hashes there and releases: throwaway by construction, because
most headers checked are headers that will never be adopted. Such a branch needs no mutual
exclusion, only the fail-closed `expect_*` generation precondition and a rebuild on
`409 tip-mismatch`.

The tip-movement hook therefore stays on the validation interface, `!cs_main`, asynchronous. The
inline `ConnectTip`/`DisconnectTip` shape is withdrawn — it holds the node's global lock across a
REST round-trip once per connected block and makes a daemon hiccup a candidate reason to fail block
connection, which a derived cache must never be. The trunk's lag behind the tip is legal everywhere
it is not explicitly closed; only block *production* needs `trunk == tip`. The producer RPC barrier
drains queued movement, reconciles the trunk and prepares the next context size before template
construction; `SolveHeader` only checks that prepared state and never resizes implicitly. Note
that mining is the case that commits *early*, before full body validation — but it is not the only
writer: a node that never mines still advances its trunk on every connected block.
