# CTAM persistence & startup reconciliation

Feature record, 2026-07-20. **Status: future work (design stub).** Sibling to
[reorg-n-ctam-orchestration.md](reorg-n-ctam-orchestration.md) — that record covers moving the
CTAM trunk while a node runs; this one covers what survives a restart and how the trunk is
re-aligned on load. Read the orchestration record first; the primitives and the
`EnsureCtamAlignedTo` orchestrator it defines are reused verbatim here.

## What already persists

The CTAM daemon is **already persistent**. It is launched with `--state-path <dir>`
([`test/ctam/ctam_server_bootstrap.py:92-101`](../../../../../../test/ctam/ctam_server_bootstrap.py)),
which is its on-disk store for the trunk tip (height/hash), the committed rewind history, and
the live context size. The test harness merely treats it as ephemeral — a `mkdtemp` that is
`rmtree`'d on stop unless a caller supplies a `state_dir` to keep
([`:163-168`](../../../../../../test/ctam/ctam_server_bootstrap.py)). The functional bootstrap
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
  (see [reorg-n-ctam-orchestration.md](reorg-n-ctam-orchestration.md)): the existing primitives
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
   default 288 — two days — since [add-block-height-into-header.md](add-block-height-into-header.md)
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
[add-block-height-into-header.md](add-block-height-into-header.md); it was 16 when this section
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
was measured, not assumed ([add-block-height-into-header.md](add-block-height-into-header.md)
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

> See also: [`doc/assumeutxo.md`](../../../../../assumeutxo.md) and
> [`doc/design/assumeutxo.md`](../../../../../design/assumeutxo.md) for what the feature does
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
