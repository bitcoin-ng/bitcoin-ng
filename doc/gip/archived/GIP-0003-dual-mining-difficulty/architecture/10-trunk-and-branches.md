# 10 — The CTAM layer: trunk, branches, and reaching a state

**Architecture.** Not consensus, but consensus depends on it behaving. Defines the two CTAM state
objects, how a required state is reached, and what the rewind window costs.

Who may write the trunk: [`11-write-discipline.md`](11-write-discipline.md). Ordering:
[`12-orchestration.md`](12-orchestration.md).

---

## 1. Vocabulary, before any flow

Two layers, and "branch" means something different in each. Getting this wrong is the most common
source of confusion in this material.

| Layer | Object | Meaning |
|---|---|---|
| **BNG** | block tree | The chain and its forks. A *BNG branch* is a competing chain |
| **CTAM** | trunk | The single committed state. A mirror of BNG's active chain |
| **CTAM** | branch | A **sparse overlay** over one trunk generation. Ephemeral, forkable, cheap |

Picture a BNG block tree with a CTAM overlay tree unfolding underneath each block. Most CTAM
branches are created, read once, and deleted.

- **The trunk is the state.** `commit` is the only call that mutates it.
- **Branch state is ephemeral.** Anything not committed can be lost, and normally is.
- A branch records `parent = trunk_key` when forked. Commit requires `parent == trunk_key`, then
  advances `trunk_key` — which **instantly orphans every sibling forked from the old generation**.
  Orphans cannot be committed. So concurrent candidate branches race, and at most one is adoptable
  per generation. That blast radius is correct, not a defect: an orphaned overlay has no base left
  to interpret it against.

Within a branch, work **chains**. A branch is a cursor, not a single hash: `cxor_count` accumulates
and `last_ctx_seed` carries the sliding-window seed forward, so successive headers chain on a branch
exactly as blocks chain on the trunk. One branch can verify N headers ahead of the tip, in order,
and **that order is load-bearing**. Nothing blocks work on an orphaned branch; it silently applies
the overlay over the wrong trunk generation.

State transitions are named by how they **end**:

| Transition | Calls | Branch ends as | Trunk |
|---|---|---|---|
| verify and forget | `cta_sha256`, `keep_branch=false` | discarded | unchanged |
| verify and keep | `cta_sha256`, `keep_branch=true` | retained, extendable, still ephemeral | unchanged |
| verify and commit | the above + `commit` | consumed | **mutated** |

Header pre-validation and fork evaluation *forget*. Speculative or multi-block work *keeps*. **Only
mining and connecting the active tip mutate.**

## 2. Branches go forward; only the journal goes back

A branch's reads fall back to the trunk, so it expresses *"trunk state plus these diffs"*. It can
extend **forward** from the trunk's checkpoint arbitrarily far. It **cannot** express a state that
existed **before** the trunk — the fallback reads would return the trunk's present bits, not the
historical ones.

That is the one-sentence answer to "why can't I just branch to height 1000". Going backwards is a
structurally different operation: the **rewind journal**, which stores what each commit overwrote.

A second constraint, and the one that actually blocks things: **a branch's context size is fixed
when it is created.** It inherits the trunk's live size. A single branch cannot replay across a
context-size transition. This is why presync verification is a segmentation problem rather than a
cost problem ([`../analysis/presync.md`](../analysis/presync.md) §5.2).

## 3. Reaching a required state

To verify header `H`, CTAM must present the state **as it was after `H`'s parent**. That state is
not addressable by height — it is the accumulated result of every mutation along that specific
branch from genesis.

| # | Route | Precondition | Cost |
|---|---|---|---|
| A | Trunk is already there | steady-state tip advance | none |
| B | Branch from the trunk | parent *is* the trunk | one branch, no mutation |
| C | Rewind then branch | fork depth ≤ `rewind_usable_depth` | `O(fork depth)` |
| D | Replay from a known-good origin | none | `O(chain length)`, or `O(distance to snapshot)` |

**All four are reachable. None is impossible.**

> Every indexed parent state is reconstructible from genesis. Reconstruction may be slow or fail
> operationally, but never because the state is logically unreachable.

So **never write "CTAM cannot build that state."** The only question is what it costs, and the worst
case — save, reset to zero, replay — always works
([`13-startup-and-persistence.md`](13-startup-and-persistence.md)).

Route D is already implemented and routinely used, which is easy to miss. `VerifyHeaderOnce` does
incremental forward replay: a retained lineage keyed by `(endpoint, parent block hash)` hands header
*N+1* the branch left behind by header *N* and clones from it, so an ordered header run extends
**one** lineage — amortised one CXOR run per header, not a replay per header. Genesis maps to CTAM's
zero state via a checkpoint-less branch creation, so verification forward from genesis works today.
A side-chain parent is reachable by walking `pprev` back to any reachable base and replaying forward
onto a disposable branch.

What is genuinely missing is only the case where **no reachable base exists** — the fork's common
ancestor with the trunk is deeper than `rewind_usable_depth` *and* the chain is one we have not
accepted. In practice that is PRESYNC ([`../STATUS.md`](../STATUS.md) P-04); a deep reorg past the
window is the majority-hashpower scenario, in which the chain has already lost and no verification
strategy helps.

**`BRANCH_STATE_MISMATCH` does not mean unreachable.** It means the cheap path did not line up this
time. Retry, or pay for the expensive path. Either way nothing was learned about the header, so the
verdict is *cannot tell* — never *invalid*.

## 4. The rewind window is 288

`rewind_history_depth` defaults to **288**, raised from 16 in CTAM 0.6.0. Inside the window,
reconciliation is `O(fork depth)`; past it, it resets and replays from genesis, `O(chain length)`.

**288 is Bitcoin Core's number**, adopted deliberately rather than invented: `MIN_BLOCKS_TO_KEEP`,
two days at a 10-minute target. Core sizes retention constants in wall-clock time — 144 a day, 288
two days, 2016 two weeks — and 256 would be 1.78 days and mean nothing. The same 288 is
`NODE_NETWORK_LIMITED_MIN_BLOCKS`, the window a pruned node promises to serve. Matching it means the
BNG rewind runway and the Core prune runway fail at the same depth rather than at two unrelated
ones.

The argument for enlarging it is **asymptotic, not a benchmark**: rewinding is itself cheap; the
objection to a small window is that the work stops being proportional to the reorg and becomes
proportional to the whole chain.

2048 (≈ two retarget periods) was considered and rejected: reorgs of that depth do not occur, the
fallback beyond the window is recompute rather than loss, and retaining 128× the journal entries is
a permanent cost paid to avoid a fallback better fixed directly.

**Always read `rewind_usable_depth` from `/status`, never the configured `rewind_history_depth`.**
The configured depth is a ceiling on the usable one, never a promise: `max_backing_drift_bits` can
shorten it, routinely so on short-retarget-period networks.

### 4.1 Measured, 2026-08-01

Release build of CTAM 0.5.1 on macOS/arm64, system allocator, `ctx_size = 27`,
`nMinorWorkRounds = 16`, 340 blocks. Reproducible with `ctam/scripts/bench_rewind_journal.py`.

| | depth 16 | depth 288 |
|---|---|---|
| daemon RSS above baseline | +24.2 MiB | **+511.5 MiB** |
| per journal entry | ~1.51 MiB | ~1.78 MiB |
| `committed_branches.bin` | 0.39 MiB | 6.87 MiB |
| commit latency, steady state | 2.9 ms | **9.7 ms** |
| `cta_sha256` latency | 1.0 ms | 1.0 ms |

Three findings:

- **The entry-count model holds; its byte cost was wrong by 6.4×.** 4,035–4,083 measured overlay
  entries per block against ~4,096 predicted, so the ~50% CXOR mutation-rate assumption and the
  negligible collision term are confirmed. But the measured cost is **~460 B per entry**, not ~70 B
  — so the journal is ~0.5 GiB at depth 288, **32× the 16 MiB trunk rather than 5×**. On disk the
  same entry costs ~6.2 B, close to the ~4 B that actually carries information, so the gap is
  representation and allocator behaviour, not depth. This moved the compaction fixes from "whenever
  the cost starts to matter" to **recommended before mainnet** ([`../STATUS.md`](../STATUS.md)
  X-04).
- **The side-file write is not a blocker.** Linear in depth because the rewrite is full, but 10 ms
  against a 600-second block interval is a 0.002% duty cycle. Where it *does* show up is a long
  replay: 288 commits at ~10 ms is ~3 s of side-file writes on top of hashing. Since a replay now
  commits per block (§6), that write is once per block, which is what
  [`../STATUS.md`](../STATUS.md) X-10 has to price and X-11 would remove.
- **Hashing is unaffected**, 1.0 ms at both depths. The journal is written and read, never searched,
  on the commit path.

**The journal cost does not scale with the trunk.** Entry count follows from the header length and
`nMinorWorkRounds`, not from `ctx_size`; a larger context changes only the collision term, in the
helpful direction. So "32× the trunk" is an artifact of sitting at the floor: at ctx 33 the same
journal is ~50% of a 1 GiB trunk. The journal is additive and near-constant; the trunk is
exponential in the dial.

### 4.2 Regtest is the pathological case

Regtest's 4-block retarget period and 8-block week mean a 288-entry window spans 36 weeks and the
context size can swing on nearly every block, so `max_backing_drift_bits` binds and
`rewind_usable_depth` sits below 288. The "at most one adjustment per window" argument is a
**mainnet** argument and does not carry.

Regtest therefore pins `REGTEST_REWIND_HISTORY_DEPTH = 16` on every daemon the functional suite
spawns. §4.1 also makes it the difference between a ~60 MiB and a ~550 MiB daemon per node, which
matters when the framework runs one per node.

## 5. Resize

The live context size changes in exactly three situations, and verification is not one of them:

| Situation | Does BNG call resize? |
|---|---|
| Forward across an epoch boundary | **Yes** — before the epoch's first block is hashed |
| Backward across one (rewind, reorg) | **No** — BNG asserts the sizes; CTAM reconstructs them from the journal and hands back a branch at the historical size |
| Verifying any header | **Never** — the branch owns its `context_size`; hashing happens there, on state that is never mutated |
| Full revalidation from nothing | **Yes, per epoch** — reset to the floor and fast-forward, applying each transition in chain order |

Verification resizing the live trunk was never a design, only an implementation shortcut. It is also
the answer to the old "resize thrash" worry: a resize is a consequence of the **tip** moving, so its
frequency is bounded by real tip changes at epoch boundaries, not by how many headers a peer offers.

**Up and down are one code path.** Shrink is a *soft release*: the logical limit drops immediately,
physical memory returns later on CTAM's schedule. BNG never waits on, polls, or asserts on
reclamation — `backing_context_size` above the live size is the contract working, not a leak.

**Transitions apply in chain order, never in bulk.** Shrink is lossy where grow is not: it discards
logical bits, and a later grow refills them from `minrndseed.blob`. Grow-then-shrink-back does
**not** round-trip. A block's CTAM state is a function of the ordered sizes along its ancestry, so
per-step resize during replay is load-bearing.

### 5.1 `max_backing_drift_bits`

A **shrink-tolerance knob, not a general spread guard.** Growth never produces drift: if live moves
27 → 28 while entries are still 27, required backing is `max(28, 27) = 28`, which is live. Drift
arises only when a journal entry is *larger* than live — which happens only after a shrink.

At the default of 2, a `−1` step drops the logical size immediately but pins the old backing until
every entry recorded at that size drains out of the journal: ≤288 blocks, ~2 days, and the absolute
waste scales with the live context (~1 GiB at ctx 33). That lands exactly where the shrink was
meant to help — the dial steps down to re-admit miners who could not hold the larger context, and
their daemon pins the larger backing for two days anyway.

Setting it to 0 is recommended and **not taken**: it trades the shrink lag for a runway that resets
at every shrink boundary, and the bounded fallback that would make that reset cheap does not exist.
The two settle together ([`../STATUS.md`](../STATUS.md) X-02, X-03).

## 6. Replay cadence: one hash, one commit

`ReplayAndCommitRun` walks its run a block at a time. Each step is hashed on an overlay created
straight over the trunk — no `clone_from`, because the previous step already committed and the
trunk *is* this block's parent state — and committed under that block's own
`(bng_height, bng_block_hash)`. A context transition is applied to the live trunk immediately
before the step that needs it and consumed by that step's commit.

That is the same cadence the tip moves at when it mines or connects a block, which is the point:
the trunk's identity is a fold over commits, so a replayed chain and a mined chain report the same
`trunk_hash` only if they commit the same number of times over the same deltas. See
[`16-trunk-hash-and-overlays.md`](16-trunk-hash-and-overlays.md).

Two things follow. Every committed block has its own rewind operand, so a disconnect can name any
height inside the window and a 288-entry journal is a 288-*block* journal. And the cost is one
side-file write per block rather than one per sixteen — unmeasured under this cadence, and the
subject of [`../STATUS.md`](../STATUS.md) X-10, with X-11 the CTAM-side way to get it back without
touching the commit count.
