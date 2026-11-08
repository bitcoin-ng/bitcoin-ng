# 13 — Startup, persistence, and reconciliation

**Architecture.** How CTAM state survives a restart, how the trunk is re-aligned on load, and the
two integrity checks that run in the startup window.

> **Correction, 2026-08-03.** This document was written on 2026-07-20 as a design stub and one of
> its central claims is now false. It said there was **"no REST surface for any of it"** — no way to
> force a save, dump state, or load a state directory. CTAM 0.5 added exactly that surface:
> `GET /admin/state`, `POST /admin/state/save` and `POST /admin/state/load`, plus live
> usable-runway and backing-size observability. Every conclusion below that rests on the absence of
> those calls is superseded; §"Startup order" and §"Full-chain audit" at the end are the current
> statement. The analysis of the daemon's own persistence internals is unaffected and still
> accurate.

Original framing follows.

Feature record, 2026-07-20. **Status: superseded in part — see the correction above.** Sibling to
[reorg-n-ctam-orchestration.md](12-orchestration.md) — that record covers moving the
CTAM trunk while a node runs; this one covers what survives a restart and how the trunk is
re-aligned on load. Read the orchestration record first; the primitives and the
`EnsureCtamAlignedTo` orchestrator it defines are reused verbatim here.

## What already persists

The CTAM daemon is **already persistent**. It is launched with `--state-path <dir>`
([`test/ctam/ctam_server_bootstrap.py:92-101`](../../../../../test/ctam/ctam_server_bootstrap.py)),
which is its on-disk store for the trunk tip (height/hash), the committed rewind history, and
the live context size. The test harness merely treats it as ephemeral — a `mkdtemp` that is
`rmtree`'d on stop unless a caller supplies a `state_dir` to keep
([`:163-168`](../../../../../test/ctam/ctam_server_bootstrap.py)). The functional bootstrap
exploits exactly this by shipping a warmed `state_dir` alongside the cached BNG datadir.

So persistence is not missing at the daemon level. What is missing is a **contract for how the
BNG block store and the CTAM `--state-path` stay consistent across a restart.**

## CTAM server-side persistence internals (Rust `StateStore`)

Confirmed directly against the CTAM daemon's source (sibling repo, `src/state/`), not just its
observed REST behavior:

**What's on disk.** `StateStore::new(path)` keeps three files under `--state-path`:
`trunk.bin`, `branches.bin`, `committed_branches.bin` (`state/store.rs:48-54`). The trunk file
is a versioned format (`b"CTAM"` magic + `u32` version, v1/v2/v3 decode paths), so old state
directories keep loading across daemon upgrades.

**Load: startup-only.** `StateStore::load() -> Option<PersistedState>` runs once, when the
daemon's `StateMachine` is constructed (`machine.rs:305-307`). If persisted state is found, the
daemon **adopts its stored context size and ignores whatever `--context-size` was requested at
launch** ("state continuity"). There is no load call anywhere else in the process lifetime.

**Save: automatic, but not equally durable on every path.** `save_state()` is private
(`machine.rs:391`) and called from exactly three places — commit (`:565`), reset (`:666`),
resize (`:745`). Reset and resize propagate a save failure as an error. **Commit does not** —
`let _ = self.save_state();` swallows it, so a commit can succeed in-memory (and be served by
`GET /status`) while silently failing to persist.

**No REST surface for any of it.** The admin routes are only `health`, `status`,
`context-size`, `reset`, and `trunk/rewind` (`api/mod.rs:31-38`). There is no `GET`/`POST
/admin/state` — no way to force a save, dump current state, or tell a **running** daemon to
reload from disk or swap to a different state directory. The only way to (re)load persisted
state today is to restart the process pointed at that `--state-path`.

**What this sharpens elsewhere in this doc:**

- **Durability granularity** (open question below): commit *does* attempt a synchronous save on
  every call, not a batched/periodic one, so in the happy path CTAM's on-disk trunk tracks its
  in-memory trunk almost immediately — narrower risk than "batching delay." The residual risk is
  that a **failed** save on the commit path is silently swallowed, so a restart after a save
  failure can leave CTAM's disk state stale with no error ever surfaced. That failure mode still
  lands CTAM *behind* its last commit, though — the cheap-to-recover direction, not the
  dangerous "ahead" one from the crash-consistency resolution above.
- **Snapshot / assumeutxo interaction** (open question below): confirms the gap is real, not
  just a documentation absence — there is no snapshot/restore primitive to give an assumeutxo
  jump a cheap path. Closing it needs new CTAM-side REST API, not just new BNG-side
  orchestration:
  - `POST /admin/state/save` — force an explicit, error-propagating checkpoint on demand (e.g.
    right before a controlled shutdown, or to bless a warmed state dir the way the functional
    test harness does today by copying files by hand).
  - `POST /admin/state/load` — reload from the on-disk store (or an explicit path) into a
    **running** daemon without a process restart; this is what a hot state-dir swap, or an
    assumeutxo-style "jump to a pre-baked trunk," would need.
  - `GET /admin/state` — introspect what's currently persisted (version, checkpoint
    height/hash) without loading it, so BNG can decide rewind vs. reset vs. already-aligned
    *before* paying for any replay.

  This is the same category of gap as the missing fast-forward orchestration on the BNG side
  (see [reorg-n-ctam-orchestration.md](12-orchestration.md)): the existing primitives
  (`AdminReset` + replay) already cover correctness, so nothing is blocked today — these three
  endpoints are what would make "reconstruct from scratch" cheap instead of necessary.

## The problem: two stores, no shared transaction

A node holds two independent persistent stores that are never committed atomically together:

| Store | Contents | On restart |
|---|---|---|
| BNG | block files + chainstate LevelDB (stock Core) | loads active tip *N* from disk; **no re-execution, no re-validation** |
| CTAM | `--state-path` trunk: tip height/hash, rewind history, context size | comes back at whatever height it last durably committed |

Because there is no atomic commit across the two — and because mining **commits the CTAM
winner before BNG finishes body validation**
([`src/node/ctam_miner.cpp:243`](../../../../../src/node/ctam_miner.cpp)) — the BNG tip and the
CTAM trunk checkpoint can legitimately sit at different heights after a restart, especially an
unclean one. Three cases, each already handled by the orchestrator:

- **Aligned** (CTAM == BNG tip) → no work.
- **CTAM ahead** (committed *N+1*, BNG flushed only *N*) → rewind to *N*.
- **CTAM behind** (BNG at *N*, CTAM at *M < N*) → fast-forward replay *M+1..N*.

## Contract

1. **CTAM is a derived cache of the BNG active chain — never authoritative.** BNG chainstate is
   the source of truth. On load, reconcile CTAM *to* the BNG active tip; never trust CTAM's
   disk state as consensus, and never let it decide the tip. This means a corrupt or missing
   CTAM state-path is always recoverable by reconciliation, never a consensus failure.

2. **Startup reconcile is one `EnsureCtamAlignedTo(chainman, active_tip)` call**, run **out of
   `cs_main`** during init (after the block index / chainstate load, before mining or accepting
   inbound blocks). It is the same rewind-vs-reset+replay logic as the runtime cold path — no
   new orchestration, just a new call site.

3. **Persistence is what makes the reconcile bounded — not an optimization.** With a persisted
   trunk, startup rewinds/replays a handful of blocks (bounded by `rewind_history_depth`,
   default 288 — two days — since [add-block-height-into-header.md](../spec/04-header-format.md)
   §4.1; regtest pins 16). Without it, every restart is `AdminReset` → replay from genesis →
   O(chain height) REST calls, which is infeasible at mainnet scale. A reconcile that exceeds
   retained rewind history falls back to reset+replay, so the deep/first-boot case still
   terminates.

4. **Replay is header-only → pruning-safe.** The CTAM work-bytes derive solely from the BNG
   header, which the block index reconstructs losslessly (`CBlockIndex::GetBlockHeader()`), so
   startup replay needs no full blocks and survives a pruned node. The promoted orchestrator
   must read headers from the index — *not* via `ReadBlock` as
   [`SyncCtamToActiveChain`](../../../../../src/test/util/setup_common.cpp) currently does
   (`:510-514`), which would trap on a pruned node.

## Resolved: crash-consistency ordering

The two recovery directions are not symmetric: CTAM *behind* BNG's durable tip is cheap to fix
(unbounded, header-only forward replay), but CTAM *ahead* of it is bounded by
`rewind_history_depth` (288 since §4.1 of
[add-block-height-into-header.md](../spec/04-header-format.md); it was 16 when this section
was written) — beyond that, recovery falls back to `AdminReset` + full replay from genesis. Because mining commits the CTAM winner before BNG finishes body
validation/flush (the commit-before-body hazard above), CTAM is routinely ahead of BNG's
*durable* tip at runtime, and a crash in that window is the dangerous direction.

**Resolution: don't try to bound it — accept reset+replay as the fallback.** There is no
practical way to fully control the flush ↔ commit interleave across two independently-durable
stores (forcing a BNG flush before every CTAM commit would defeat BNG's own batched-flush
design for no real gain). So the rule is simply: if a post-crash ahead-gap exceeds
`rewind_history_depth`, `EnsureCtamAlignedTo` falls through to `AdminReset` + full replay from
genesis, same as any other unreconcilable divergence. Nothing is lost — the BNG chain is the
source of truth and headers replay losslessly from the block index — it is just a slower
startup path in the (expected to be rare) case of an unclean shutdown with a large ahead-gap.
This is already the reset-fallback behavior `EnsureCtamAlignedTo` needs regardless, so no new
mechanism is required; this section just accepts it as the answer instead of trying to bound
the gap away.

**Partly done since:** the journal now retains 288 checkpoints rather than 16, so the ahead-gap
that triggers the reset fallback is two days wide instead of ~2.7 hours, and it is *already*
durable — `committed_branches.bin` is written under the same checkpoint generation as the trunk,
so the deepened runway survives restart, which is exactly the case this section is about. That
was measured, not assumed ([add-block-height-into-header.md](../spec/04-header-format.md)
§4.2.3): the deeper journal costs ~1.78 MiB of RSS per entry and takes the side-file rewrite on
each commit from ~2.9 ms to ~9.7 ms. The write cost lands on the commit path this section
describes, so it is worth naming: it is linear in depth, and a full rewrite rather than an
incremental append.

**Future work (not needed now):** a `CtamRewindLog` alongside `--state-path`, or incremental
journal persistence in place of the full rewrite, would shrink the cost further. Deferred;
today's answer is still "live with occasional reset+replay."

## Resolved: state-path lifecycle vs the BNG datadir

**They do not share a directory, and are not co-managed.** BNG's datadir and CTAM's
`--state-path` are separate, independently-owned stores — by design, not by omission. The
CTAM daemon is expected to be operable off-box, on a different machine over the network
([`CTAMClientOptions`](../../../../../src/crypto/ctam_client.h) is host:port, not a local
path); a shared/co-located directory would only make sense for the same-machine case and
would need special-casing for the remote one anyway. Treating them as separate stores keeps
one deployment model for both.

Trust, however, is unaffected by this physical separation: CTAM is still treated as one
logical unit with the node, not an independently-trusted peer — the "derived cache, BNG is
the source of truth" contract above holds regardless of where `--state-path` physically
lives. Consequently `-reindex` / `-reindex-chainstate` do not reach into CTAM's state-path at
all; if CTAM's own state is stale or divergent after a BNG reindex, ordinary
`EnsureCtamAlignedTo` reconciliation (rewind/replay, or reset+replay per the resolution above)
is what brings it back in line — no coupled wipe is needed or attempted.

## Resolved: snapshot / assumeutxo interaction

> See also: [`doc/assumeutxo.md`](../../../../assumeutxo.md) and
> [`doc/design/assumeutxo.md`](../../../../design/assumeutxo.md) for what the feature does
> on the BNG/Core side — this section only covers its interaction with CTAM's trunk state.

Loading a UTXO snapshot jumps the BNG tip to height *H* without replaying blocks *1..H* — but
headers for that whole range are still present (headers-first sync predates snapshot load), so
`EnsureCtamAlignedTo` can reconcile CTAM to *H* the same header-only way it reconciles anything
else. **A large replay is not the default outcome — it only happens when CTAM's own persisted
state is unlucky**, i.e. too far behind *H* to be covered by the ordinary rewind-vs-replay path
(exactly the same "unreconcilable divergence" case as the crash-consistency resolution above,
not a new failure mode):

- **Ordinary case — CTAM already has state near *H*** (a node that was already running and
  tracking the chain, then loads a newer/later snapshot): reconcile is the normal cheap
  rewind/replay, nothing special.
- **Unlucky case — no usable CTAM state near *H*** (most commonly a brand-new node bootstrapping
  straight from a snapshot, so CTAM has no prior state at all): falls through to the same
  `AdminReset` + full header replay from genesis already accepted as the fallback answer above.
  It is a one-time cost paid once at first bootstrap, not a recurring one.

The `POST /admin/state/save` / `load` endpoints proposed above would let this "unlucky" case be
made cheap too (bundle or fetch a pre-baked CTAM state dir alongside the UTXO snapshot, instead
of replaying headers from genesis) — future work, not required for correctness today.

## Other open questions (defer to implementation)

- **Durability granularity.** Whether every per-block commit is `fsync`-durable or the daemon
  batches, which sets the worst-case post-crash rewind distance -> out of scope here (the CTAM daemon is already persistent, and the orchestrator already handles the rewind-vs-reset+replay logic; the only open question is how often the daemon actually flushes to disk, which is a CTAM-side implementation detail). However as future work stub -> we might want to revisit the durability assumptions as fsync can lie (not just expensive).[^1]
- **Multi-node / shared-daemon.** Out of scope here (one daemon per node is the norm — see the
  memory-index note); a shared daemon has no single authoritative active chain to reconcile to.

## Deliverable

A startup hook calling `EnsureCtamAlignedTo(chainman, active_tip)` out of `cs_main`, plus a
decided answer to the crash-consistency ordering and the state-path lifecycle questions above.
No new trunk-movement machinery — this record adds a **call site and a durability contract**,
not a new mechanism.

## Footnotes

[^1]: `fsync` can lie, not just be expensive: Alagappan et al.'s *"Protocol-Aware Recovery for
    Consensus-Based Storage"* (FAST '18) shows that traditional `fsync` assumptions fail across
    modern I/O abstractions — OS bugs and device firmware frequently report false successes for
    data writes. Robust systems must treat local storage as untrustworthy and lean on
    cryptographic checksums and distributed consensus to recover from phantom, misdirected, or
    lost writes. Relevant here because every durability assumption in this doc (the crash
    consistency resolution, the commit-path `save_state()` swallowed-error finding) ultimately
    rests on `fsync`/durable-write guarantees holding — this paper is a reminder they're not
    absolute, on either the BNG or the CTAM side.
    Alagappan, R., et al. (2018). *Protocol-Aware Recovery for Consensus-Based Storage.*
    Proceedings of the 16th USENIX Conference on File and Storage Technologies (FAST '18).


---

# Current: startup order, and the two integrity checks

Added 2026-08-03, superseding the open questions above wherever they conflict.

## The derived-cache contract

**The CTAM trunk is derived from the headers and is never authoritative.** Headers are the authority;
the trunk is a cache of the state they imply. Three things follow, and they settle most of the
questions this document originally raised:

- a disagreement between the trunk and a replay from the headers is resolved **in favour of the
  replay, unconditionally** — there is no ambiguity to arbitrate;
- a trunk that lags is legal, and is repaired forward rather than treated as corruption;
- no CTAM failure may fail block *connection*. It marks derived state dirty and is repaired.

## Startup order

`AppInitMain`, after chainstate load and **before `connman->Start()`** makes inbound blocks
possible — so the trunk is aligned and no peer can move the chain during any of it:

```text
1. one-time reconcile to the settled active tip     (always; failure is a hard InitError)
2. -ctamverifychain                                  (opt-in, off by default)
3. RecheckRecentBlockProofs                          (always; last -checkblocks blocks)
```

Step 2 runs **before** step 3 so the checkpoint it saves is one the node has just declared aligned,
and it leaves the trunk back at the tip.

Step 3's ordering was decided deliberately: it runs **after** the reconcile, not before. After the
reconcile the trunk sits at the active tip, so all *N* checks are rewinds from a state the node has
just declared aligned. Before it, the trunk sits wherever it persisted, so a check could be a
forward replay from exactly the state whose integrity is in question — and a failure could not be
told apart from a stale trunk, which is the one distinction the check exists to make.

## `RecheckRecentBlockProofs`

Replaces — not restores — the stateless PoW recheck that Core runs on block-index reload. The
deleted check was `CheckProofOfWork(hash, nBits, …)`: energy dial only, and stateless, which BNG
cannot do. Removing it outright was wrong.

It runs the **full** BNG work check over the last `-checkblocks` blocks (default 6; `0` means the
whole chain): the trusted `WorkRequirements` triple, bound by `CheckHeaderProofOfWork`, then the
CTA-SHA256 digest. That covers `nMajorWorkCtxSize` and `nMinorWorkRounds`, which the deleted check
never did.

- **Oldest-first**, so CTAM's retained lineage extends one branch *N* times rather than replaying
  the ancestry *N* times.
- Depth bounded by `rewind_usable_depth`, read from one `/status` call taken **before** `cs_main`.
- `cs_main` is held across the whole batch, because a trunk commit between two headers would clear
  CTAM's branch registry mid-run.
- Typed outcome: `INVALID` → `InitError`; `CANNOT_TELL` → log and continue; `OK` → log.

## Full-chain audit: `-ctamverifychain`

The counterpart at the other end of the depth scale. **save → reset → replay**, on the one daemon:
`AdminSaveState(fsync=true)`, `AdminReset(persist=true)`, then `ReplayAndCommitRun` from height 0 to
the tip, chunked at 4096 blocks per `cs_main` acquisition. No second instance, no admission policy,
no second context — the one-daemon invariant is untouched.

**What it proves, which is what fixes when to run it.** Replaying the trunk from the headers proves
*the cache matches the headers*. It is a cache-integrity check — the CTAM analogue of `-checklevel`
— **not** consensus re-validation, and it never marks a block invalid whatever it finds. So: on
operator demand, after a crash that left persistence known-dirty, on suspicion of corruption.
**Not on reorg, not routinely at startup, not on a timer.**

The node is blind for the whole run: with the trunk away from the tip it can neither mine nor resolve
inbound header verification. That is the `-reindex` trade, not a defect, and it is why the interface
is a startup flag.

Four things the design left open and the implementation had to decide:

- **"The replay disagrees with the saved state" had no observable meaning.** CTAM exposes no state
  digest, and save writes only to the configured path, so two states can never be held side by side
  and diffed. Meaning was supplied instead by a per-step observer on `ReplayAndCommitRun`: every
  header's digest is checked against its own period's trusted requirement *at the moment the state
  that produced it comes into existence*. A plain replay would rebuild *a* trunk and prove nothing.
  This is stronger than a diff at the tip — a 256-bit assertion per block, and the first place a
  divergent bit touched a run is the height it names.
- **A divergence does not stop the replay.** The state transition does not depend on the digest, so
  the run continues to the tip and the node is left with an aligned trunk rather than a stump. First
  ten divergent heights logged individually, the rest counted, then `InitError` naming both remaining
  explanations — a replay-determinism bug, or a trunk that had been wrong — and stating that the
  rebuilt state was kept, because headers are the authority.
- **The stateless half is separated out and treated differently.** `CheckHeaderProofOfWork`'s pure
  half runs per chunk *before* the replay. It needs no daemon and no state, so a failure there is
  block-index corruption outright and aborts without building a trunk on top of it.
- **"Restore" costs nothing.** `AdminReset(persist=true)` overwrites the save by design, so the save
  is not a thing to load back. Its value is that an unwritable state directory is discovered with the
  trunk still intact, before anything is destroyed. After that, an abort leaves a *shorter prefix of
  the same chain*, which the ordinary reconcile finishes forward on the next start. There is no
  separate restore path, and therefore none to get wrong.

**Replay determinism was settled before this shipped**, as required — it destroys a working trunk
before building its replacement, so offering it earlier would have made a determinism bug present as
chain corruption with the evidence already deleted. `feature_dual_pow.py` phase G restarts with the
flag and re-proves all 28 blocks of a chain carrying both retargets and ordered
27 → 28 → 29 → 28 → 29 context transitions. Two limits, stated so nobody reads more into it: 28
regtest blocks is not scale, and the **negative** direction is untested — nothing in the CTAM surface
lets a test perturb trunk bits and watch the check report a divergence
([`../STATUS.md`](../STATUS.md) T-05).
