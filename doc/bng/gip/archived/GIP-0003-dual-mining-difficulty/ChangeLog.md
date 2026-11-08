# GIP-0003 — ChangeLog

Everything GIP-0003 changed, in one place.

**Scope.** This branch (`feature/GIP-0003-2d-diff`) starts where GIP-0004 (CTAM REST mining
interface) ended, at merge `03b93ba7f7`. The 44 commits after that point are GIP-0003;
`git diff 03b93ba7f7..HEAD` reproduces exactly what is listed below (≈3.8k lines of `src/`
change, ≈12.7k lines of GIP-0003 documentation and model, plus the functional-test work).

**One sentence.** GIP-0003 makes the *second* difficulty dial move: `nMajorWorkCtxSize` now
retargets on alternating weeks beside `nBits`, and the whole validation path was rebuilt around a
single *trusted* work requirement so a peer's header can no longer pick its own difficulty.

Read [energy-vs-mem.md](spec/00-two-dials.md) for the model, [plan.md](rationale/decisions.md) for the decisions
(§5.1–§5.7), [unified-pow-check.md](spec/02-work-requirements.md) for the validation argument.

---

## 1. Consensus

### 1.1 The alternating-week schedule

New consensus parameters in `src/consensus/params.h`:

| Field | Meaning |
|---|---|
| `dual_pow_epoch` | Unix time from which weeks are counted (each network's genesis time) |
| `dual_pow_week_seconds` | Length of one adjustment week |

`GetDualPowAdjustment(pindexPrev, params)` (`src/pow.cpp`) returns `ENERGY` on even weeks and
`MEMORY` on odd weeks. The week index is derived from the **parent's median time past**, never
from the candidate's timestamp, so a miner cannot choose which dial its block adjusts. Before
`dual_pow_epoch` the rule stays at week one (`ENERGY`), which also keeps it well-defined for the
synthetic chains unit tests build.

### 1.2 Energy dial (`nBits`)

`GetNextWorkRequired` gained one early return: during a `MEMORY` week it returns the parent's
`nBits` unchanged — including on `fPowAllowMinDifficultyBlocks` networks, so the min-difficulty
exception cannot leak an energy change into a memory week. Otherwise Bitcoin Core's retarget
arithmetic is untouched.

### 1.3 Memory dial (`nMajorWorkCtxSize`)

New `GetNextCtamMajor(pindexPrev, params)`. It moves only at a retarget boundary, only in a
`MEMORY` week, and only in whole exponent steps:

- observed timespan clamped to `[target/4, target×4]` (Core's rule, verbatim);
- `≤ target/2` → `+1`; `≥ target×2` → `−1`; anything between → `0` (the deliberate dead zone);
- result clamped to `[BNG_MAJOR_WORK_CTX_SIZE_DEFAULT (27), BNG_MAJOR_WORK_CTX_SIZE_MAX (63)]`;
- integer arithmetic only — no floating point on a consensus path.

The `{-1, 0, +1}` cap (§5.3) halves the nominal 4× jump limit to 2× per adjustment, because a
memory step also *evicts* miners who cannot hold the context; see [model/README.md](analysis/model/README.md)
for why a `+2` step measures nearer 5.6× than 4×.

### 1.4 Chainwork prices both dials

**Reversed 2026-08-02.** Chainwork was originally `nBits`-only; it now measures *attempts × cost
per attempt*:

```
GetBlockProof(block) = attempts << (nMajorWorkCtxSize − BNG_MAJOR_WORK_CTX_SIZE_DEFAULT)
```

A `+1` memory step doubles a block's contribution. At the floor the shift is zero, so the value is
bit-for-bit Bitcoin Core's and every existing chainwork constant stays valid until the dial moves.
`GetBlockEnergyProof` keeps Core's attempts-only expression under its own name.

The original argument — memory acts in aggregate, so a per-block term would double-count — does not
survive: the energy retarget is a controller over inter-block *time*, not over cost, so after a
memory step and the following retarget, blocks cost twice as much and accrue the same `nBits`
work as before. See [plan.md §5.2](rationale/decisions.md) and
[fast-forward-vs-rewind-of-ctam-overlay.md §7](analysis/ctam-overlay-reachability.md), which
also records the accepted centralisation trade.

### 1.5 Timespan and chainparams

`nPowTargetTimespan` dropped from two weeks to **one week** on mainnet, testnet, testnet4 and
signet — one retarget period is now one adjustment week. Each network got a `dual_pow_epoch` at
its genesis time and a `dual_pow_week_seconds` of one week.

Regtest is retuned for testability: a 4-block period and a week of 8 blocks (two periods per
week), and `fPowNoRetargeting` is now `!opts.pow_retargeting` — frozen difficulty stays the
default, and GIP-0003 retargeting is opt-in via `-test=powretargeting`
(`src/chainparams.cpp`, `src/kernel/chainparams.h`, `src/common/args.cpp`).

The regtest assumeutxo height-110 `blockhash` was updated. The UTXO set is content-identical to
Core's, so `hash_serialized` and `m_chain_tx_count` did not move; only the block hashes differ,
because BNG headers carry the extra CTAM work fields and the chain is CTAM-mined.

### 1.6 `nHeight` in the header (BNG header v2)

The header carries its own absolute height. Full width, no encoding, no epoch, no wrap handling:
`header.nHeight` *is* the height the block claims to be at, and genesis is 0.

```text
offset  size  field                        offset  size  field
   ...                                       110     1  nMinorWorkRounds
   104     4  nBits                          111     4  nHeight            <-- new
   108     2  nMajorWorkCtxSize              115     4  nNonce
   ---   119  total  (was 115)
```

`nHeight` sits after the work fields and before `nNonce` so the nonce stays the trailing four
bytes: CTAM mining mutates a 4-byte window at `nonce_offset`, and keeping that window trailing
means the daemon side changes by exactly one number it is already given.
`BNG_HEADER_V1_SIZE`/`BNG_HEADER_V1_NONCE_OFFSET` were *replaced* by the v2 constants (119/115) —
there is no v1 chain to read, so there is no dual-parse path and no activation bit.

The value is a **claim**, not a proof. Consensus height still comes from the connected parent;
the field is checked *against* it and never used instead of it. What it buys is that a batch of
headers states its own position before it connects, which is the only thing the claimed-height
prefilter in §3 uses it for. Rationale, the width decision, and the fence on what may never read
an unverified claim are in
[add-block-height-into-header.md](spec/04-header-format.md) §2, §2.3 and §5.4.

Every network's genesis was re-mined and its `chainparams.cpp` hash updated, and every
CTAM-mined test chain and cached functional datadir was invalidated — the header bytes changed,
so every block hash changed.

`CBlockIndex` needed no new member (it already has `nHeight`) and `CDiskBlockIndex` no new
serialized field (it already persists that height); both header-reconstruction paths
(`CBlockIndex::GetBlockHeader`, `CDiskBlockIndex::ConstructBlockHash`) fill the field from it.
`CompressedHeader` (`src/headerssync.h`) carries it too, so the REDOWNLOAD phase can still
reconstruct a committed header hash.

---

## 2. The unified proof-of-work check

The central structural change. Previously `nBits` was checked against the schedule and the CTAM
digest was checked separately; the two other work fields were unbound, and CTAM was asked to
verify a header using *the header's own* claimed difficulty — a self-referential proof.

### 2.1 `WorkRequirements`

```c++
struct WorkRequirements { uint32_t nBits; uint16_t nMajorWorkCtxSize; uint8_t nMinorWorkRounds; };
```

The trusted counterpart to the three peer-supplied header fields, produced by
`GetNextWorkRequirements(pindexPrev, pblock, params)` (`src/pow.h`, `src/pow.cpp`).
`nMinorWorkRounds` is carried as a consensus constant so the requirement is complete in one place.

### 2.2 `CheckHeaderProofOfWork`

Two overloads, both pure — no chain access, no lock, no daemon:

- **header-only**: every one of the three header fields must equal the expected tuple, and the
  expected `nBits` must derive a usable target;
- **complete**: the above, then `CheckProofOfWork(work_hash, expected.nBits, …)` against an
  externally computed CTA-SHA256 digest — `expected.nBits`, never `header.nBits`.

The header's `GetHash()` is never measured against the work target; it is the block's identity.
See [idenity-hash-vs-pow-hash.md](spec/03-block-identity.md).

### 2.3 `ContextualCheckBlockHeader`

`src/validation.cpp` now establishes the trusted tuple exactly once and everything downstream
consumes it:

- `bad-diffbits` for a wrong `nBits` (unchanged);
- new `bad-ctam-major` for a wrong `nMajorWorkCtxSize`;
- new `bad-height` for a `nHeight` that is not `pindexPrev->nHeight + 1` (§1.6) — the same
  "trusted value, then equality" shape, placed with the other pure equality checks before the
  CTAM round-trip because it is deterministic, *not* because the round-trip is expensive;
- `ContextualCheckBlock` additionally requires the BIP34 coinbase height and `block.nHeight` to
  agree, reusing `bad-cb-height` rather than minting a reason for a state `bad-height` excludes;
- the `-ctamtestdiffbits` functional-test escape hatch is folded *into* the trusted tuple rather
  than living as a second accepted value.

`CheckBlockHeader` does not check `nHeight`: like the rest of BNG's work checks it is
state-sensitive, and with no parent there is nothing to compare against (§2.5).

### 2.4 CTAM verification is no longer a bool

`CtamMiningBackend::VerifyHeader` returns a `CtamVerificationResult` with a
`CtamVerificationStatus` (`src/node/ctam_miner.h`):

| Status | Validation outcome |
|---|---|
| `VALID` | accept |
| `INVALID_HEADER` | `state.Invalid(..., "high-hash", …)` |
| `BRANCH_STATE_MISMATCH` | `state.Error("ctam-state-mismatch: …")` — *cannot tell*, not invalid |
| `TRUNK_MOVED` | `state.Error("ctam-trunk-moved: …")` |
| `BACKEND_UNAVAILABLE` | `state.Error("ctam-unavailable: …")` |

The distinction is the point: a *cannot tell* must not become peer punishment, or an attacker
could get honest peers banned. `VerifyHeader` also takes the trusted `WorkRequirements`, the
parent's height/hash/context size, the parent index and the active tip.

### 2.5 Stateless PoW removed where it was never valid

- `CheckBlockHeader` no longer runs a stateless `CheckProofOfWork` — BNG PoW is state-sensitive
  and can only be checked once the parent index is known.
- `BlockTreeDB::LoadBlockIndexGuts` no longer rechecks PoW on reload (`src/node/blockstorage.cpp`).
  The old check was `CheckProofOfWork(hash, nBits, …)` — energy dial only, and stateless, which BNG
  cannot do. **Removing it outright was wrong and has been replaced, not restored** (2026-08-02):
  `RecheckRecentBlockProofs` (`src/validation.h`) rechecks the last *N* blocks (`-checkblocks`,
  default Core's `DEFAULT_CHECKBLOCKS = 6`; `0` means the whole chain) with the *full* BNG work
  check — the trusted `WorkRequirements` triple from `GetNextWorkRequirements`, bound by
  `CheckHeaderProofOfWork`, then the CTA-SHA256 digest via `CtamMiningBackend::VerifyHeader`. That
  covers `nMajorWorkCtxSize` and `nMinorWorkRounds`, which the deleted check never did.

  `VerifyHeader` already supplies the hard parts: it rewinds a ctam branch (ctam overlay) to a historical parent,
  handles a parent below the trunk (`parent_is_trunk_ancestor`), enforces the runway bound itself,
  reuses one retained lineage across an ordered run, and — critically — reports
  `BRANCH_STATE_MISMATCH` as *cannot tell* rather than invalid, which a startup check must not
  treat as a corrupt index. So the work is wiring, not new validation logic.

  It cannot live inside the leveldb iteration — there is no tip and no CTAM backend at that point —
  so it runs in `AppInitMain` (§4.4). Depth is bounded by `rewind_usable_depth`, read from one
  `/status` call before `cs_main` is taken; that runway is what the 288-entry journal is for.

  **Ordering, decided deliberately: it runs *after* the one-time reconcile, not before.** After the
  reconcile the trunk sits at the active tip, so all *N* checks are rewinds from a state the node
  has just declared aligned. Before it, the trunk sits wherever it persisted, so a check could be a
  forward replay from exactly the state whose integrity is in question — and a failure could not be
  told apart from a stale trunk, which is the one distinction this check exists to make.

  Blocks are checked oldest-first so CTAM's retained verification lineage extends one branch *N*
  times rather than replaying the ancestry *N* times. `cs_main` is held across the whole batch,
  because a trunk commit between two headers would clear CTAM's branch registry mid-run — the same
  reason `ProcessNewBlockHeaders` holds it across its batch.

  The full startup-order analysis — the reconcile's three paths, why a replay is *not* a proof
  check, and a correction to the "no CTAM backend at that point" clause above — is in
  [`diagrams/startup-timeline/`](../../diagrams/startup-timeline/README.md), with a diagram deck
  in [`reconcile-then-recheck/`](../../diagrams/startup-timeline/reconcile-then-recheck/README.md).
- `GenerateLegacySha256dBlock` is gone from `src/rpc/mining.cpp`; there is no non-CTAM mining path
  left. `CtamMiningBackend::Enabled()` and `-ctammining` were removed with it — CTAM is mandatory
  ([harden-ctam-mining.md](rationale/2026-07-19-ctam-mandatory.md)).

#### 2.5.1 Full-chain CTAM audit: `-ctamverifychain` (2026-08-02)

The counterpart at the other end of the depth scale from §2.5. `RecheckRecentBlockProofs` rewinds
a few blocks from an aligned trunk; this rebuilds the trunk outright and re-proves the whole chain
against what the rebuild produced. `VerifyCtamChainByReplay` (`src/validation.h`,
`src/validation.cpp`), reached only through the opt-in startup flag `-ctamverifychain`.

**save → reset → replay → restore, on the one daemon.** Specified in
[fast-forward-vs-rewind-of-ctam-overlay.md](analysis/ctam-overlay-reachability.md) §8.7, and
built from CTAM 0.5 calls that already existed (§6): `AdminSaveState(fsync=true)`, then
`AdminReset(persist=true)`, then `ReplayAndCommitRun` from height 0 to the tip. No fast-forward
instance, no admission policy, no second context — the one-daemon invariant is untouched.

**What it proves, which is what fixes when to run it.** The trunk is derived, never authoritative
([persistence-n-reconciliation.md](architecture/13-startup-and-persistence.md), Contract #1), so replaying it
from the headers proves *the cache matches the headers*. It is a cache-integrity check — the CTAM
analogue of `-checklevel` — not consensus re-validation, and it never marks a block invalid
whatever it finds. So: on operator demand, after a crash that left CTAM persistence known-dirty, on
suspicion of corruption. **Not on reorg, not routinely at startup, not on a timer.**

The node is blind for the whole run: with the trunk away from the tip it can neither mine
(`EnsureProducerReady` needs the tip's next-child context) nor resolve inbound header verification.
That is the `-reindex` trade, not a defect, and it is why the interface is a startup flag and why
the call sits beside the one-time reconcile in `AppInitMain`, before `connman->Start()` (§4.4).

Four points where the implementation had to decide something the spec left open:

- **The per-header proof check is the operation.** `ReplayAndCommitRun` gained an optional
  `ReplayStepObserver` (§6); the audit passes one that runs `CheckHeaderProofOfWork(header,
  expected, digest, …)` on every step, against the trusted `WorkRequirements` from
  `ExpectedWorkRequirements` — never the header's own claims. A plain replay would rebuild *a*
  trunk and prove nothing; checking each digest as the state that produced it comes into existence
  is what makes "the replay disagrees with the saved state" observable at all. There is no state
  digest in the CTAM surface to diff directly, and a 256-bit digest per block is a stronger
  statement than one comparison at the tip would be.
- **A divergence does not stop the replay.** The state transition does not depend on the digest, so
  the run continues to the tip and the node is left with an aligned trunk rather than a stump. The
  first ten divergent heights are logged individually, the rest counted. Startup then stops with an
  `InitError` that names the two remaining explanations — a replay-determinism bug, or a trunk that
  had been wrong — and says the rebuilt state was kept, because headers are the authority.
- **A pure-header failure is different and aborts immediately.** `CheckHeaderProofOfWork`'s
  stateless half runs per chunk *before* the replay; it needs no daemon and no state, so a failure
  there is block-index corruption outright, reported as such, and no trunk is built on top of it.
- **"Restore" costs nothing.** Nothing is destroyed until the daemon confirms a durable pre-replay
  checkpoint — an unwritable state directory is discovered with the trunk still intact. After that,
  an abort leaves a *shorter prefix of the same chain*, which the ordinary `EnsureCtamAlignedTo`
  completes by replaying forward. There is no separate restore path to get wrong.

The walk is chunked at 4096 blocks per `cs_main` acquisition to bound the driver's own memory; that
is invisible to CTAM, which commits one block at a time whatever size the chunk is.

**Prerequisite OP8 (replay determinism), settled here.** §8.7 required bit-identical replay to be
shown before this operation is offered, since it destroys a working trunk before building its
replacement. `feature_dual_pow.py` phase G is that demonstration: the chain phases A–F build
carries both retargets and the ordered 27 → 28 → 29 → 28 → 29 context transitions OP8 names, and a
single bit a resize reproduced differently would flip a digest and fail its target. All 28 blocks
re-prove. What is *not* covered is the negative direction — no test yet forces a divergence and
observes `DIVERGED`, because nothing in the CTAM surface lets a test perturb trunk bits.

### 2.6 Digest byte order

`DigestMeetsTarget` (`src/node/ctam_miner.h`, `src/node/ctam_miner.cpp`) reads a CTA-SHA256 digest
as a **little-endian** 256-bit integer, matching `UintToArith256` and Core's block-hash convention.
Before CTAM 0.5.1, BNG and the daemon's `hash_meets_target` shared the same big-endian bug, so
they agreed with each other and nothing looked broken. Both were fixed together; this changes the
accepted digest set and must stay in lockstep with the daemon.

---

## 3. P2P headers handling

`src/net_processing.cpp`, `ProcessHeadersMessage`:

1. `CheckHeadersAreContinuous` moved **first** — the batch shape must be established before any
   height is derived from its first parent. It now also requires the *claimed* heights to count
   up by one, evaluated in 64-bit so a header claiming `UINT32_MAX` cannot wrap into its
   successor. A batch failing this contradicts itself whatever it connects to, so `Misbehaving()`
   on it is sound, exactly as for the existing hash-link requirement.
2. `GetBranchPeriodWorkRequirementsForHeaderBatch(first_parent, active_tip, header_count, params)`
   (`src/pow.cpp`) asks whether the active tip's requirement is provably the batch's requirement.
   It returns `nullopt` — *cannot prefilter* — for a boundary-crossing batch, a first parent that
   does not share the tip's period-boundary ancestor, and every
   `fPowAllowMinDifficultyBlocks` network.
3. `GetClaimedPeriodWorkRequirementsForHeaderBatch(claimed_first_height, active_tip, …)` — new —
   answers the same question for a batch that connects to nothing we hold, from the batch's own
   `nHeight` claim (§1.6). The claim selects **which of our own trusted tuples** to test the
   batch against; it is never a source of a tuple. Having no parent, it cannot check the
   boundary ancestor, so an honest peer's fork can be measured against the wrong tuple and fail.
   It is consulted **only** when the batch's first parent is absent from the index: when there is
   a parent and the trusted path still declined, it declined knowing that parent's position and
   boundary ancestry, which is strictly better information than the claim.
4. `CheckHeadersPoW` takes that optional tuple *and whether it is trusted*. With a trusted tuple,
   `HasValidProofOfWork` binds all three header fields before the batch can enter
   `HeadersSyncState`'s claimed-chainwork accounting, and a failure is punished. With a
   claim-selected one, a failure is a **cannot tell**: the batch is dropped and the peer is
   **not** punished — banning there would let an attacker get honest peers banned by feeding them
   headers with mis-stated heights. With neither, only compact-target sanity is applied and
   contextual validation decides later.
5. The batch's parent is looked up **again** after headers-sync, because `HeadersSyncState` may
   have swapped in its REDOWNLOAD batch; the earlier lookup described only the wire batch.

None of this makes the branch-period tuple derivable from height. The claim tells us the claimed
*period index*; it says nothing about *which boundary block* the branch crossed
([unified-pow-check.md](spec/02-work-requirements.md) §6.1).

This is a prefilter, not a proof: CTA-SHA256 replay still happens in `ContextualCheckBlockHeader`.
Its limits are written down in [only-partial-anti-DoS.md](spec/07-p2p-headers.md).

---

## 4. One CTAM client per node, and its lock discipline

Previously each call site constructed a throwaway `CtamMiningBackend{gArgs}`.

- `NodeContext::ctam_mining` (`std::shared_ptr<CtamMiningBackend>`) is now the single backend,
  handed to `ChainstateManager::SetCtamMiningBackend()` and reachable from validation via
  `GetCtamMiningBackend()` (`src/node/context.h`, `src/validation.h`, `src/init.cpp`).
- `GetSharedCtamRestClient(options)` returns the process-local client for one endpoint.

### 4.1 `node::CtamNodeSync` — new (`src/node/ctam_sync.h`, `src/node/ctam_sync.cpp`, 670 lines)

Node-scoped owner of the CTAM trunk:

- `EnsureCtamAlignedTo(chainman, target, client)` — reconcile the trunk to any block-tree index
  (not only the active tip): rewind and replay to the last common ancestor when inside retained
  rewind history, otherwise reset and replay from genesis. Headers come from the block index only,
  so it works on a pruned node. Never called with `cs_main` held.
- `CommitConnectedBlock` / `RewindDisconnectedBlock` — steady-state O(1) tip movement, idempotent.
- `CommitReorgPivot(disconnected, first_connected)` — the disconnected suffix and the first adopted
  block consumed atomically.
- `RepairActiveTip()` — lazy repair after an async mutation failure or a mined winner that never
  became the tip.
- `EnsureProducerReady(required_context_size)` — the blocking producer barrier: reconcile to the
  tip, then prepare the context size the tip's next child needs.

Failures log and mark the derived state dirty rather than propagating: CTAM is a derived cache,
never authoritative ([persistence-n-reconciliation.md](architecture/13-startup-and-persistence.md),
Contract #1). Header validation stays fail-closed until repair succeeds.

### 4.2 `node::CtamChainNotifications` — new

A `CValidationInterface` registered in `AppInitMain`, bridging `BlockConnected` /
`BlockDisconnected` / `UpdatedBlockTip` / `ActiveTipChange` / `BlockChecked` to `CtamNodeSync`.
Trunk writes therefore fire on the validation-interface worker — never synchronously under
`cs_main`, never inside consensus header validation (§5.7,
[reorg-n-ctam-orchestration.md](architecture/12-orchestration.md)).

### 4.3 Two mutexes and a lock order

- `GetCtamTrunkMutex()` serializes every read-status-then-mutate-trunk sequence across the process
  (mining's precondition check and winner commit; sync's reconcile/commit/rewind).
- `GetCtamVerificationGenerationMutex()` serializes branch-based verification against async connect
  commits, so a commit cannot clear CTAM's branch registry between two headers of one ordered
  `ProcessNewBlockHeaders` run.

**Invariant:** validation may hold `cs_main` then the verification-generation mutex, but never
takes the trunk mutex — no `cs_main → trunk-mutex` edge exists. Verification detects a concurrent
generation change through paired CTAM tip preconditions and rebuilds once from a fresh status
instead of rejecting the header. See [trunk-write-discipline.md](architecture/11-write-discipline.md).

### 4.4 Startup

`AppInitMain` performs a one-time reconcile to the settled active tip, after chainstate load and
before `connman->Start()` makes inbound blocks possible. A failure is a hard `InitError`, not a
silently misaligned start.

Two checks follow it, in this order, and both are in that same window for the same reason — the
trunk is aligned and no peer can move the chain yet:

1. `-ctamverifychain` (opt-in, off by default): the full-chain save → reset → replay audit
   (§2.5.1). It runs first so the checkpoint it saves is one the node has just declared aligned,
   and it leaves the trunk back at the tip.
2. `RecheckRecentBlockProofs` (always): the last `-checkblocks` blocks (§2.5).

---

## 5. Mining

- `BlockAssembler::CreateNewBlock` sets `pblock->nMajorWorkCtxSize = GetNextCtamMajor(...)`
  instead of pinning the floor (`src/node/miner.cpp`) — the memory dial is now actually mined.
- `generateBlocks` / `generateblock` call `EnsureCtamProducerReady` first (`src/rpc/mining.cpp`):
  drain the validation-interface queue, repair dirty state, prepare the next child's context size,
  and re-check that the tip did not move underneath the off-lock barrier — retry if it did, rather
  than stacking a resize onto the wrong parent.
- `NotifyCtamTipChanged()` / `WaitForCtamMiningCancellation()`: a tip change signals the mining
  thread to stop its job cooperatively; the applier waits for a terminal daemon state before any
  resize, rewind or commit (§5.5).
- `BuildCtamDifficulty` now has two overloads — from a *trusted* header (own template, or a header
  already in the index) and from `WorkRequirements` (everything else).
- `bitcoin-util grind` was rewritten (`src/bitcoin-util.cpp`): the old multi-threaded SHA256d nonce
  loop cannot compute a BNG digest at all, so it now drives the CTAM daemon over `-ctamresturl`,
  polling a mining job rather than issuing one unbounded blocking request.

---

## 6. CTAM REST client — CTAM 0.5 surface

`src/crypto/ctam_client.h`, `src/crypto/ctam_client.cpp` (+688 lines):

- **Problem codes.** `CtamRestError` carries HTTP status and a `problem_code`, with
  `IsProblem(code)` — this is what makes *cannot tell* distinguishable from *invalid*.
- **Status** grew backing/required context size, rewind depth and usable depth, oldest retained
  rewind entry, pending resizes, resize mode and seed blob, persisted height/hash and
  `state_in_sync`.
- **Branch API**: `CreateBranch`, `ListBranches`, `GetBranch`, `CloneBranch`, `DeleteBranch(es)`,
  `RewindBranch`; `PostCtaSha256Message` gained `clone_from` and expected-trunk preconditions.
- **Resize**: `AdminResizeContext` (non-destructive live resize) and `EnsureContextSize`;
  `MAX_MAJOR_CONTEXT_SIZE = 63` mirrors the daemon's ceiling (the *consensus* maximum is still an
  open GIP-0003 question). `AdminReset` no longer accepts BNG checkpoint metadata — CTAM 0.5
  forbids labelling a freshly seeded trunk — and gained `persist`.
- **Persistence**: `AdminState`, `AdminSaveState`, `AdminLoadState`.
- **`ReplayAndCommitRun(run, observe_step = {})`**: oldest-first replay, **one commit per header**.
  Each step is hashed on its own overlay over the trunk its predecessor committed, then committed
  under that block's own `(height, block_hash)` — the cadence every tip-moving path already had, so
  a replayed chain and a mined chain reach the same `trunk_hash`
  ([architecture/16-trunk-hash-and-overlays.md](architecture/16-trunk-hash-and-overlays.md)). A
  context transition is applied to the live trunk immediately before the step that needs it and
  consumed by that step's commit.
  The optional `ReplayStepObserver` sees each step with the CTA-SHA256 digest CTAM produced for it,
  before that step commits; throwing from it aborts the run and releases the in-flight branch.
  Reconciliation passes nothing and discards the digests — it is rebuilding a derived cache
  from headers already checked. Only the full-chain audit (§2.5.1) passes one.
- `CtamTrunkMatchesBlock(status, height, hash, ctx_size)` — shared by mining's already-committed
  shortcut and sync's idempotent commit/rewind checks.

Build: `crypto/ctam_client.cpp` and `crypto/ctam_mining.cpp` moved out of `bitcoin_node` into a new
`bitcoin_ctam` static library, so `bitcoin-util` can link the CTAM client without the executables
that want neither inheriting libevent (`src/CMakeLists.txt`).

### 6.1 Rewind window raised to 288 (CTAM side)

`rewind_history_depth` defaults to 288 instead of 16 — Core's `MIN_BLOCKS_TO_KEEP`, two days at a
10-minute target ([add-block-height-into-header.md](spec/04-header-format.md) §4.1). Inside
the window, `EnsureCtamAlignedTo` reconciles in `O(fork depth)`; past it, it resets and replays
from genesis (`src/node/ctam_sync.cpp:125`), which is `O(chain length)`.

Nothing in BNG changed for it. Both depth-sensitive call sites — the fallback test (`:125`) and
the runway test (`:349`) — read `rewind_usable_depth` from `/status` and encode no constant, which
is the invariant this raise depends on: `max_backing_drift_bits` can still shorten the usable
window below the configured one, routinely so on short-retarget-period networks.

What did change on this side is the test bootstrap. `test/ctam/ctam_server_bootstrap.py` pins
`REGTEST_REWIND_HISTORY_DEPTH = 16` on every daemon it spawns, via CTAM's new
`--rewind-history-depth` flag (§4.3 of the same document). Regtest's 4-block retarget period would
swing the context size inside the window and truncate it anyway, and the framework runs one daemon
per node — at 288 that is ~550 MiB each rather than ~60 MiB, measured in §4.2.3.

The window is block-granular for its whole depth: every committed block gets its own journal
operand, because every path that moves the trunk commits one block at a time
([architecture/16-trunk-hash-and-overlays.md](architecture/16-trunk-hash-and-overlays.md) §6). A
288-entry window is a 288-block window, which is what §4.4 / Q2 asked for.

---

## 7. RPC

`getblock` and `getblockheader` now *document* `major_work_ctx_size`, `minor_work_rounds` and
`historymmrroot` in their `RPCResult` (the fields were already emitted).

---

## 8. Tests

### Unit (`src/test/`)

`pow_tests.cpp` (+259) — week parity from parent MTP; memory clamp and floor; dead-zone
boundaries; the inactive dial carrying forward; chainwork pricing the memory dial (§1.4);
`CheckHeaderProofOfWork` binding the period requirement before the digest; the batch prefilter
using the active tip only inside a shared period.

`bng/ctam_miner_tests.cpp` (+952, 19 new cases) — little-endian digest comparison and unusable
compact targets; CTAM 0.5 status/branch/problem surfaces; create-rewind-pure-pop; folded
fast-forward depth inference; admin persistence/reset/resize; replay segmentation at epoch runway
and tip tail; shrink-then-regrow in checkpoint order; persistence lag after commit; tip change
stopping an active job; and the verification family — disposable parent branch with retained
lineage, off-tip parent without mutating the trunk, rewind to common ancestor and replay of a
competing parent, wrong rewind metadata, one retained lineage across an ordered header chain,
genesis mapped to CTAM zero state, a single rebuild after tip mismatch, and the failure taxonomy.

`ctam_rest_client_tests.cpp` no longer skips; `miner_tests`, `validation_block_tests`,
`blockfilter_index_tests` and `setup_common` were updated for the mandatory-CTAM setup.

Added 2026-08-02: `bng/ctam_miner_tests.cpp::replay_observer_sees_every_step_digest_before_its_commit`
— the `ReplayStepObserver` hook the full-chain audit hangs its proof check on: every step is seen
with its digest before the segment commits, and an observer that throws aborts the run without
leaking the in-flight branch.

### Functional (`test/functional/`)

- **`feature_dual_pow.py` (new, 330 lines)** — the end-to-end GIP-0003 test, seven phases:
  A energy week (nBits rises, ctx frozen) → B crossing the week boundary via parent MTP →
  C memory week (ctx rises, nBits frozen) → D rejection of non-consensus and below-floor context
  sizes → E shrink-then-regrow applying transitions in chain order → F invalidate/reconsider
  across a resize boundary, plus a deep rewind beyond the retained runway that reset-replays and
  reconverges → **G (added 2026-08-02) `-ctamverifychain`**: restart, rebuild the trunk from the
  zero state, and re-prove all 28 blocks of the chain A–F built, including its ordered
  27 → 28 → 29 → 28 → 29 transitions. This is the OP8 determinism demonstration §8.7 required
  before the audit could ship (§2.5.1).
- **`ctam_node_isolation.py` (new, 279 lines)** — per-node daemon isolation.
- **`test_framework/ctam_block_solver.py` (new, 421 lines)** — in-framework CTAM block solving.
- **`test/ctam/ctam_server_bootstrap.py` (new, 293 lines)** — one CTAM daemon per node, with
  deterministic ports and state directories. `ctam_mining_flows.py` remains the deliberate
  shared-daemon exception.
- `test_runner.py`: `ctam_*` added to the allowed script prefixes; `ctam_mining_flows.py` and
  `ctam_node_isolation.py` promoted to base scripts; `feature_dual_pow.py` runs extended.
- A broad sweep of upstream functional tests was repaired for BNG headers, the `bngr` bech32 HRP
  and CTAM-mined chains (address/blocktools/messages framework helpers, wallet, rpc and p2p
  tests, plus `feature_bng_replay_protection.py`).

Test designs live in [tests/](tests) — seven retarget designs (00–06) and eight reorg designs
(01–07); measured expectations in [pow-retarget-diff-tests.md](tests/history.md).

---

## 9. Documentation and model

Roughly 12.7k lines of specification, analysis and decision record were written alongside the code.

### 9.1 Restructure, 2026-08-03

The directory was reorganised by subject and all work tracking consolidated. What changed:

- **[README.md](README.md) rewritten from scratch.** It had still specified the two-lane `nMemBits`
  model with SHA256d/CTAM algorithm switching that was accepted in March and never built. It now
  carries the normative summary and — the part that did not exist anywhere before — *the cascade*:
  why making one difficulty dial movable forced the block-identity change, the chainwork change, the
  header format change and the CTAM orchestration layer. The original text is
  [archive/2026-03-23-two-lane-nMemBits.md](archive/2026-03-23-two-lane-nMemBits.md).
- **[STATUS.md](STATUS.md) created**, consolidating **fourteen** parallel trackers — the
  repository-root `TODO`, `broken_design.md`, `broken_tests.md`, and eleven lists inside this
  directory. Four of those existed only because an earlier one had gone stale. Every item now has a
  permanent id; no other document may carry a GIP-0003 checkbox. The old→new id map is in that
  file's Provenance table.
- **Files regrouped** into `spec/` (normative), `architecture/` (the CTAM layer and its ordering),
  `rationale/` (dated decisions), `analysis/` (explicitly non-normative), `tests/` and `archive/`.
- **Nine documented contradictions with the tree resolved**, including: chainwork described as
  `nBits`-only in three places after the 2026-08-02 reversal; a "current code status as of
  2026-07-15" section claiming `GetNextCtamMajor` did not exist; a `Status: not implemented` header
  on an implemented design that had been flagged stale in two other lists and fixed in neither; a
  "no REST surface for any of it" claim that CTAM 0.5 had falsified; and a retired 603-line document
  still cited as an authority by four live ones.
- **Archived documents are truncated to stubs** carrying a section→destination map, or banner-marked
  as records. Leaving a retired document at full length and un-flagged is what produced the last
  problem above.

### 9.2 The documents

Normative: [spec/00-two-dials.md](spec/00-two-dials.md),
[01-retarget-schedule.md](spec/01-retarget-schedule.md),
[02-work-requirements.md](spec/02-work-requirements.md),
[03-block-identity.md](spec/03-block-identity.md),
[04-header-format.md](spec/04-header-format.md), [05-chainwork.md](spec/05-chainwork.md),
[06-header-validation.md](spec/06-header-validation.md),
[07-p2p-headers.md](spec/07-p2p-headers.md).

Architecture: [10-trunk-and-branches.md](architecture/10-trunk-and-branches.md),
[11-write-discipline.md](architecture/11-write-discipline.md),
[12-orchestration.md](architecture/12-orchestration.md),
[13-startup-and-persistence.md](architecture/13-startup-and-persistence.md),
[14-locking.md](architecture/14-locking.md).

Rationale: [decisions.md](rationale/decisions.md) (§5.1–§5.7 and §6),
[2026-07-19-ctam-mandatory.md](rationale/2026-07-19-ctam-mandatory.md).

Analysis: [presync.md](analysis/presync.md),
[ctam-overlay-reachability.md](analysis/ctam-overlay-reachability.md),
[model/](analysis/model/README.md) — a runnable Python model of the memory dial (`bng_dualpow.py`,
`viz.py` and three notebooks), and where the "a `+2` step costs ~5.6×, not 4×" figure comes from.

Tests: [tests/](tests/README.md), including
[header-change-playbook-aka-broken-tests.md](tests/header-change-playbook-aka-broken-tests.md) — read that before the next header or
digest change; it is the same five failure groups every time.

Also added in this window: `doc/ctam/` orchestration use cases OUC-001…OUC-005, the state algebra,
the integration guide and the "lifestory" diagram set;
`doc/bng/gip/drafted/GIP-0009-history-mmr-root/README.md`.

---

## 10. Deliberately not done

- ~~No consensus maximum for `nMajorWorkCtxSize`~~ — **closed 2026-08-02.**
  `BNG_MAJOR_WORK_CTX_SIZE_MAX = 63` is now a consensus bound, enforced statelessly in
  `CheckBlockHeader` beside the floor and clamped in `GetNextCtamMajor`. It had to close: it is
  what bounds `GetBlockProof`'s chainwork shift (§1.4), and a bound living in one daemon build is
  not a bound.
- ~~No memory contribution to chainwork~~ — **closed 2026-08-02**, see §1.4 and §5.2.
- Regtest retargeting stays opt-in behind `-test=powretargeting`; upstream frozen-difficulty
  behaviour remains the regtest default.
- Remaining known gaps are tracked in **[STATUS.md](STATUS.md)**, and nowhere else.
