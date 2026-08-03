# GIP-0003 — decisions

**The decision record.** Every GIP-0003 decision, dated, with the argument that produced it and —
where one was overturned — the argument it replaced.

House rules for this file:

- **Reversals append; they do not overwrite.** A superseded decision keeps its text, gains a
  forward pointer, and the new entry states plainly what the old argument got wrong. §5.2 is the
  worked example.
- A decision here says *why*. What the rule **is** belongs in [`../spec/`](../spec/00-two-dials.md);
  what **landed** belongs in [`../ChangeLog.md`](../ChangeLog.md); what is still **open** belongs in
  [`../STATUS.md`](../STATUS.md).
- Numbering is preserved from the original plan (§5.1–§5.7) and from the orchestration list
  (D1–D7), because both are cited widely. The two overlap; the cross-reference is below.

| | Decision | Date | D-number |
|---|---|---|---|
| [§5.1](#51-energy-gating--week-gated-decided-2026-07-28) | Both dials are week-gated; neither retargets continuously | 2026-07-28 | D5 |
| [§5.2](#52-chainwork--both-dials-decided-2026-08-02-superseding-the-nbits-only-rule-of-2026-07-28) | Chainwork prices both dials | **2026-08-02**, reversing 2026-07-28 | D6 |
| [§5.3](#53-memory-step-range--101-decided-2026-07-28) | Memory step range is `{-1, 0, +1}` | 2026-07-28 | D7 |
| [§5.4](#54-decreasing-nmajorworkctxsize--bng-calls-resize-ctam-owns-the-release-decided-2026-07-28) | Shrink: BNG calls resize, CTAM owns the release | 2026-07-28 | D1 |
| [§5.5](#55-mining-job-lifecycle--a-tip-change-cancels-nothing-else-interrupts-decided-2026-07-28) | A tip change cancels the mining job; there is no fourth job state | 2026-07-28 | D2, D4 |
| [§5.6](#56-where-the-live-size-may-change--three-places-and-verification-is-not-one-decided-2026-07-28) | Three places may resize; verification is not one | 2026-07-28 | — |
| [§5.7](#57-who-may-write-the-trunk--committed-tip-movement-only-the-hook-stays-async-decided-2026-07-28) | Only committed tip movement writes the trunk; the hook stays async | 2026-07-28 | D3 |
| [`2026-07-19-ctam-mandatory.md`](2026-07-19-ctam-mandatory.md) | CTAM enforcement is non-optional on every network | 2026-07-19 | — |
| [§6](#6-block-identity-is-the-proof-of-work-hash-decided-2026-08-02) | A block's identity *is* its proof-of-work hash | 2026-08-02 | — |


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
[fast-forward-vs-rewind-of-ctam-overlay.md §7](../analysis/ctam-overlay-reachability.md).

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
[fast-forward-vs-rewind-of-ctam-overlay.md §7.5](../analysis/ctam-overlay-reachability.md). If it
proves too strong the lever is the exponent step cap (§5.3), not the chainwork formula.

### 5.3 Memory step range — **`{-1, 0, +1}`. Decided 2026-07-28.**

Use the KISS controller simulated in
[`02-convergence.ipynb`](../analysis/model/02-convergence.ipynb): retain the existing observation window,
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

Full record and work list: [`trunk-write-discipline.md`](../architecture/11-write-discipline.md).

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

---

## 6. Block identity **is** the proof-of-work hash — decided 2026-08-02

`CBlockHeader::GetHash()` is removed. There is no member function that names a block from header
bytes alone. A BNG block is identified by its CTA-SHA256 digest — the same digest that proves its
work. The rule is [`../spec/03-block-identity.md`](../spec/03-block-identity.md); this entry is why.

### What the superseded model said

That BNG has two hashes — SHA256d over the header for *identity*, CTA-SHA256 for *proof* — and that
the two must be carefully kept apart at every call site. That model generated six standing risks,
four of them high and open.

### Why it was withdrawn

They were not six independent bugs. They were one bug restated six times:

> Bitcoin Core's entire admission, relay and anti-DoS design rests on the property that **you cannot
> name a block without having done its work.** BNG broke that property and then tried to
> re-establish it by auditing every inherited call site.

That audit is unbounded. Every `min_pow_checked=true`, every "already known header" shortcut, every
compact-block fast path and every future backport is a fresh opportunity to reintroduce the same
class of bug — because upstream code is *written* against the invariant BNG removed. Keeping a cheap
block name that anyone can compute means keeping an object that looks like a verified block, indexes
like a verified block, and costs nothing to forge.

Restoring the invariant deletes the class rather than patrolling it. Under this decision an
unverified header is not a block with a pending check; it is a **nameless byte string**. It cannot be
a map key, cannot be relayed, cannot be an `inv`, cannot be a parent link, and cannot be "already
known". An unbounded audit is replaced by a type-level fact.

### What it costs, accepted knowingly

Identity stops being locally computable. Naming a block requires the parent's CTAM state, therefore
the parent, therefore ancestry back to genesis. Four consequences follow directly, and all are
consequences with defined implementations rather than open questions:

- the header pipeline becomes strictly sequential and parent-anchored;
- `headerssync`'s two-phase design loses its premise — PRESYNC means "check cheaply without
  storing", and there is no cheap check — and is replaced by a prefilter that spends no digests,
  never accepts, and never punishes;
- reindex and `loadblock` become ordered forward walks;
- `CDiskBlockIndex` must **store** the id rather than derive it at load, which makes the block index
  trusted rather than re-checked — the same status `blk*.dat` already has — and buys a set of cheap
  load-time consistency checks in exchange.

One deliberate carve-out: `GetHeaderPreimageId()`, a SHA256d over the header bytes, exists for local
caches only — seen-header dedupe, the rejected-header cache, log lines for headers with no id yet.
It is not a member function, is not called `hash`, and never reaches disk, the wire, or a consensus
map key.

### Cost of getting it wrong, for the record

Changing the digest — algorithm, byte order, or replay segmentation — changes every block id. That
means a new genesis and a new chain: old block files, indexes, CTAM state, test chain caches and
genesis constants all become invalid. No dual mode, no migration. This is affordable exactly once,
because BNG is pre-launch, and it is why the byte-order fix (2026-07) and this decision were both
taken before any network exists.
