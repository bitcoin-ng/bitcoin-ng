# Startup order: where the CTAM proof recheck goes, and why

Analysis record, 2026-08-02. What runs when inside `AppInitMain`, what the
one-time CTAM trunk reconcile actually does, and why re-verifying the last *N*
block proofs after it is not the double-verification it looks like.

This started as four questions against three sentences in
[`ChangeLog.md`](../../gip/archived/GIP-0003-dual-mining-difficulty/ChangeLog.md)
§2.5. One of those sentences turned out to be wrong; §3 records the correction.
Normative rules live in [`consensus-rules.md`](../../consensus-rules.md) — this
document is the reasoning behind one init-order decision.

A visual retelling of the same material is in
[`reconcile-then-recheck/`](reconcile-then-recheck/README.md).

---

## 1. The timeline

Everything below happens inside a single function,
[`AppInitMain`](../../../src/init.cpp) (`src/init.cpp:1370`). "Before
`AppInitMain`" is not a distinction any of this turns on.

| Where | What happens |
|---|---|
| `init.cpp:1742` — Step 7 | → `InitAndLoadChainstate` (`init.cpp:1243`) |
| `init.cpp:1300` | `ChainstateManager` constructed; block tree DB opened |
| `init.cpp:1309` | **`CtamMiningBackend` constructed** and handed to `chainman` |
| `init.cpp:1355` | → `LoadChainstate` → `chainman.LoadBlockIndex()` |
| `chainstate.cpp:43` | → `BlockTreeDB::LoadBlockIndexGuts` — **the leveldb iteration** |
| `chainstate.cpp:122` | `LoadChainTip()` — first moment an active tip exists |
| `init.cpp:1863` — Step 11 | import blocks; wait for a tip block |
| `init.cpp:1980` — Step 12 | tip read under `cs_main` |
| `init.cpp:2009` | `CtamNodeSync` constructed |
| `init.cpp:2013` | **the one-time reconcile** — `EnsureAlignedTo(chainman, tip)` |
| `init.cpp:2025` | **the full-chain audit**, only with `-ctamverifychain` — `VerifyCtamChainByReplay(chainman)` |
| `init.cpp:2064` | **the recheck** — `RecheckRecentBlockProofs(chainman, -checkblocks)` |
| `init.cpp:2080` | CTAM validation-interface hooks registered |
| later in Step 12 | `connman->Start()` — inbound P2P becomes possible |

The reconcile must land after chainstate load and before `connman->Start()`, and
must not hold `cs_main` (`node/ctam_sync.h:33`). The audit and the recheck sit
between the reconcile and the P2P start.

The audit is off by default and is the only one of the three that is
`O(chain length)`. It belongs in this window for a stronger reason than the
recheck: it resets the trunk to the zero state and rebuilds it, so the node can
neither mine nor resolve inbound header verification while it runs. Nothing that
needs consensus service may be started until it finishes — which is the same
trade `-reindex` makes. §5's argument for "after the reconcile, not before"
applies to it too: the pre-replay checkpoint it saves is then one the node has
just declared aligned. See
[fast-forward-vs-rewind-of-ctam-overlay.md](../../gip/archived/GIP-0003-dual-mining-difficulty/analysis/ctam-overlay-reachability.md)
§8.7.

## 2. "The leveldb iteration"

`BlockTreeDB::LoadBlockIndexGuts` (`src/node/blockstorage.cpp`) — the
`CDBIterator` walk over the `b`-prefixed records in `blocks/index` that
materializes one `CBlockIndex` per stored header. Upstream Bitcoin Core calls
`CheckProofOfWork(hash, nBits, …)` from inside that loop; BNG deleted it,
because BNG's proof is not a pure function of the header.

Deleting it outright was wrong, and the replacement is
`RecheckRecentBlockProofs` (`src/validation.h:473`), which runs later and does
strictly more: it covers `nMajorWorkCtxSize` and `nMinorWorkRounds`, which the
deleted stateless check never did.

## 3. Why it cannot run inside the iteration — correcting one claim

`ChangeLog.md` §2.5 and the doc comment at `src/validation.h:459-460` both say
the check cannot run there because "there is no tip and no CTAM backend at that
point." **The "no CTAM backend" half is false.** The backend object is
constructed at `init.cpp:1309`, before `LoadChainstate` is called, and the CTAM
daemon is a hard prerequisite that is already running — CTAM is mandatory on
every path ([harden-ctam-mining.md](../../gip/archived/GIP-0003-dual-mining-difficulty/rationale/2026-07-19-ctam-mandatory.md)).

There are three real blockers, and they are more interesting than the wrong one:

1. **No tip.** `LoadChainTip()` runs after `LoadBlockIndex()`
   (`node/chainstate.cpp:122` vs `:43`). `RecheckRecentBlockProofs` walks back
   *N* from `ActiveChain().Tip()`; during the iteration there is nothing to walk
   back from.
2. **No linked ancestry mid-loop.** Entries come out of leveldb in key order;
   `pprev` and `nHeight` are assigned by the sort-and-link pass *after* the
   iteration completes. Without the parent there is no
   `ExpectedWorkRequirements(pindexPrev, …)`, and BNG's work requirement is
   branch-period-constant, not a function of height — see
   [`unified-pow-check.md`](../../gip/archived/GIP-0003-dual-mining-difficulty/spec/02-work-requirements.md)
   §6.1.
3. **No reconciled trunk, and no `CtamNodeSync` to reconcile it.** The daemon
   being up is not the same as its trunk pointing at this node's chain. At
   iteration time the trunk sits wherever it persisted at last shutdown —
   possibly on a branch this node has since abandoned. `CtamNodeSync` is not
   constructed until `init.cpp:2008`.

Blocker 3 is the one that leads directly to the ordering decision.

## 4. What the reconcile actually is

`EnsureCtamAlignedTo` (`src/node/ctam_sync.cpp:87`). A boot-time handshake
between the daemon's *persisted* trunk and this node's chain:

1. `GET /status`. If `bng_height` / `bng_block_hash` already equal the target
   (or the target is genesis and the daemon is in the canonical zero state),
   return — after one `AdminSaveState` if live state and persistence disagree.
   **This is the normal restart path, and it hashes nothing.**
2. Otherwise, look up CTAM's trunk tip in the block index and take
   `LastCommonAncestor(ctam_tip, target)`. Rewind the trunk to it using the
   journal — walking back at most one 16-block replay segment to find a real
   checkpoint — then `ReplayAndCommitRun` the headers forward to the target.
3. If no usable checkpoint reaches the ancestor: `AdminReset(persist=true)`,
   then replay from genesis.

The direction of authority matters: the reconcile does not check the chain
against CTAM. It declares the chain authoritative and forces CTAM to match it.
CTAM is a derived cache, never the source of truth — Contract #1 in
[`persistence-n-reconciliation.md`](../../gip/archived/GIP-0003-dual-mining-difficulty/architecture/13-startup-and-persistence.md).

## 5. Why the recheck runs after it, not before

After the reconcile, the trunk sits at the active tip by construction.
Re-verifying block *h* is then a **rewind** from the tip down to *h*'s parent —
the direction the 288-entry journal and `rewind_usable_depth` exist to serve,
and the same primitive `VerifyHeader` already uses on a branch.

Run it first and the trunk sits at an arbitrary persisted position: behind the
range, ahead of it, or on an abandoned branch. Verifying *h* becomes a forward
replay from an unaudited state, and a negative result is ambiguous — bad header,
or merely stale trunk? Separating those two is the *only* thing this check is
for, so running it first destroys its own signal. `BRANCH_STATE_MISMATCH` means
*cannot tell*, and a startup check must not read a cannot-tell as a corrupt
index.

## 6. Is this double verification? No — three reasons

The natural objection: the reconcile replays headers one by one through
CTA-SHA256 and lands on the tip state, so hasn't it already verified the work?

**(a) The replay discards the digest.** `ReplayAndCommitRun`
(`src/crypto/ctam_client.cpp:974`) posts each header's work bytes, receives a
`CtaSha256Result`, and inspects only `branch_kept` / `branch_key`. There is no
`DigestMeetsTarget` anywhere on that path — compare `ctam_miner.cpp:355`, where
the mining path checks it explicitly. The replay establishes *"the state machine
can consume this header"*, not *"this header's digest is below its target"*. A
header with a garbage nonce replays perfectly happily.

*Since 2026-08-02 that is true of the reconcile by choice rather than by
construction: `ReplayAndCommitRun` takes an optional `ReplayStepObserver` that
sees each step's digest. Reconciliation still passes nothing — see §8 — while
`VerifyCtamChainByReplay` passes one that checks every digest against a
recomputed requirement.*

**(b) The replay trusts the header's self-declared difficulty.**
`ctam_sync.cpp:68` — `.difficulty = BuildCtamDifficulty(header)`, read straight
off the header being replayed. Nothing recomputes the *required* triple, so a
chain of headers all claiming an easy `nBits` / `nMajorWorkCtxSize` replays as
cleanly as the honest one. This is exactly the half of GIP-0003 that matters:
the retarget rule.

**(c) On a normal restart the reconcile replays nothing.** §4 step 1 returns
early having computed zero hashes. The genesis reset+replay is the fallback
path, not the usual one.

The two operations therefore answer different questions:

| | Question answered | Difficulty source |
|---|---|---|
| Reconcile | Is CTAM's state the state my chain implies? | the header's own claim |
| Recheck | Do the last *N* headers carry the work my rules require? | `ExpectedWorkRequirements`, recomputed |

## 7. What the recheck does

`RecheckRecentBlockProofs` (`src/validation.cpp:4823`):

- One `GET /status` **before** `LOCK(cs_main)` to read `rewind_usable_depth`.
  Requesting more depth than the runway allows would produce a predictable
  cannot-tell, so the depth is bounded instead: `depth ≤ rewind_usable_depth + 1`
  (verifying the tip itself is a rewind of zero blocks).
- Depth from `-checkblocks`, default Core's `DEFAULT_CHECKBLOCKS = 6`; `≤ 0`
  means the whole chain. Genesis is excluded — no parent, so no period
  requirement to check against.
- **Oldest-first**, so each header's verification branch becomes the next one's
  clone source: one branch extended *N* times, not *N* replays of the ancestry.
- `cs_main` held across the whole batch, because a trunk commit between two
  headers would clear CTAM's branch registry mid-run — the same reason
  `ProcessNewBlockHeaders` holds it across its batch.

Per block: `ExpectedWorkRequirements(pindexPrev, header, params)` derives the
trusted triple; `CheckHeaderProofOfWork` binds the header to it (pure, so a
mismatch is unambiguous corruption and costs no round-trip); then
`CtamMiningBackend::VerifyHeader` re-derives the CTA-SHA256 digest on a branch
rewound to the parent.

Three outcomes, and the distinction between the last two is the point:

| Result | Init behaviour (`init.cpp:2066`) |
|---|---|
| `OK` | `LogInfo`, continue |
| `CANNOT_TELL` — runway too short, daemon unreachable, `BRANCH_STATE_MISMATCH`, `TRUNK_MOVED` | `LogWarning` "not evidence of a corrupt block index", continue |
| `INVALID` — a stored header fails its own period's requirement | `InitError` "Block index corruption … Restart with -reindex" |

## 8. One open item this surfaced — half taken, half still open

`ReplayAndCommitRun` already has each step's digest in hand and threw it away.
Asserting `DigestMeetsTarget(result.digest, step.difficulty.energy_difficulty)`
per step would cost nothing and would make the reset+replay path self-verifying
for the energy dial, closing a gap where a corrupt chain is currently replayed
into CTAM without complaint.

**Taken, for one caller (2026-08-02).** The hook now exists: an optional
`ReplayStepObserver` on `ReplayAndCommitRun`. `VerifyCtamChainByReplay`
(`-ctamverifychain`, `src/validation.cpp:4928`) passes one, and it is stronger
than the idea above — it checks against `ExpectedWorkRequirements`, recomputed
from the parent, not the header's self-declared triple, so it closes §6b as well
as the digest gap. That is what makes the full-chain audit an audit rather than a
rebuild.

**Still open for ordinary reconciliation**, which passes nothing. Enabling it
there is now a one-line change, and the reasons not to take it blind are: the
reconcile has no access to the recomputed requirement (`ExpectedWorkRequirements`
is private to `validation.cpp`), so it would be the weaker §6b-bound check; and
`EnsureCtamAlignedTo` is reached from `noexcept` runtime commit paths where a
throw becomes `m_dirty = true` rather than a report, so the failure would have to
be a log, not an abort. Neither is a blocker; it is a decision nobody has made.

It would **not** make the startup recheck redundant either way: it would still do
nothing on the common no-op path (§6c).

## 9. Sites carrying the corrected claim

The "no CTAM backend at that point" wording from §3 appears in two places and is
wrong in both:

- `src/validation.h:459-460` — the `RecheckRecentBlockProofs` doc comment
- [`ChangeLog.md`](../../gip/archived/GIP-0003-dual-mining-difficulty/ChangeLog.md)
  §2.5, the paragraph beginning "It cannot live inside the leveldb iteration"

The same paragraph's "so it runs in `AppInitMain`" is imprecise for a second
reason: the leveldb iteration is *also* in `AppInitMain`. The real statement is
"in Step 12, after chainstate load."

## Related documentation

- [`reconcile-then-recheck/`](reconcile-then-recheck/README.md) — this document as a diagram deck
- [`ChangeLog.md`](../../gip/archived/GIP-0003-dual-mining-difficulty/ChangeLog.md) §2.5, §4.4 — the source paragraphs
- [`persistence-n-reconciliation.md`](../../gip/archived/GIP-0003-dual-mining-difficulty/architecture/13-startup-and-persistence.md) — Contract #1, CTAM as a derived cache
- [`reorg-n-ctam-orchestration.md`](../../gip/archived/GIP-0003-dual-mining-difficulty/architecture/12-orchestration.md) — why the reconcile must not hold `cs_main`
- [`unified-pow-check.md`](../../gip/archived/GIP-0003-dual-mining-difficulty/spec/02-work-requirements.md) — §6.1, why the work requirement is not a function of height
- [`harden-ctam-mining.md`](../../gip/archived/GIP-0003-dual-mining-difficulty/rationale/2026-07-19-ctam-mandatory.md) — CTAM as a mandatory dependency
- [`lock-analysis/`](../lock-analysis/README.md) — where `cs_main` is held around CTAM round-trips
- [`consensus-rules.md`](../../consensus-rules.md) — the normative rules
