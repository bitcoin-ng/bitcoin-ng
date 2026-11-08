# OUC-003 — restart reconciliation

A node holds two persistent stores that are **never committed atomically together**:

| Store | Contents | On restart |
|---|---|---|
| BNG | block files + chainstate LevelDB (stock Core) | loads active tip *N* from disk; no re-execution, no re-validation |
| CTAM | `--state-path` trunk: tip height/hash, rewind history, context size | comes back at whatever height it last durably committed |

There is no shared transaction across the two, so after a restart — especially an unclean one —
the BNG tip and the CTAM checkpoint legitimately sit at different heights. This use case is the
orchestration that puts them back together.

It is the only one where **the direction is diagnosed rather than chosen.** Everywhere else BNG
knows what it wants CTAM to do; here it has to first find out what happened.

a. Read CTAM's checkpoint — `GET /status` gives `bng_height` and `bng_block_hash`.

b. Locate that checkpoint in BNG's block index and compare it to the active tip. Three outcomes:

   i.   **Aligned** (CTAM == BNG tip) — no work.
   ii.  **CTAM ahead** (it committed *N+1*, BNG flushed only *N*) — rewind to *N*.
   iii. **CTAM behind** (BNG at *N*, CTAM at *M < N*) — fast-forward replay *M+1..N*, which is
        [OUC-002](../OUC-002-branch-fast-forward/README.md).

   In the general case CTAM's checkpoint is not an ancestor of the tip at all, so the real
   operation is: find `LastCommonAncestor`, rewind to it, then replay forward from there.

c. If that path is not available — the gap exceeds retained rewind history, or the common
   ancestor is genesis — fall through to `POST /admin/reset` plus a full header replay from
   genesis.

Since CTAM 0.4.0, "rewind to it" is three calls rather than one: create an empty branch, rewind
that branch to the target checkpoint, commit it untouched without metadata (pure pop is
automatic). The resulting trunk is bit-identical to what a direct trunk-rewind primitive would
have produced, restored context seed included. Two things change for this use
case. The failure is now **diagnosable before it is destructive** — the rewind either produces a
branch or refuses, and nothing has moved either way, so an over-deep jump can be detected without
first having tried it. And the mining interlock sits on the commit, which is where it belongs at
startup anyway, since alignment runs before mining or inbound blocks are accepted.

## The asymmetry, and why the bad direction is the common one

The two recovery directions are not symmetric:

- **CTAM behind** is cheap and unbounded — header-only forward replay, any distance.
- **CTAM ahead** is bounded by `rewind_history_depth` (default 288 since CTAM 0.6.0, was 16).
  Past that, recovery degrades to reset + full replay.

And *ahead* is not the rare direction. Mining commits the CTAM winner **before** BNG finishes
body validation and flush ([`ctam_miner.cpp:359`](../../../../src/node/ctam_miner.cpp)), so at
runtime CTAM is routinely ahead of BNG's durable tip. A crash lands in that window by default.

**This was considered and deliberately not fixed.** Forcing a BNG flush before every CTAM commit
would defeat Core's batched-flush design for no real gain, and there is no practical way to
control the interleave across two independently-durable stores. The accepted answer is: let an
oversized ahead-gap fall through to reset + replay. Nothing is lost — BNG is the source of truth
and headers replay losslessly from the block index — it is just a slower startup after an
unclean shutdown.

## The contract this rests on

**CTAM is a derived cache of the BNG active chain, never authoritative.** BNG chainstate is the
source of truth; reconcile CTAM *to* it, never the reverse, and never let CTAM decide the tip.
The consequence that matters operationally: a corrupt or missing CTAM state-path is always
recoverable by reconciliation, and is never a consensus failure.

Three things follow, all already decided:

- **Replay is header-only, therefore pruning-safe.** CTAM work-bytes derive solely from the BNG
  header, which the block index reconstructs losslessly via `CBlockIndex::GetBlockHeader()`. No
  full blocks are read, so this survives a pruned node.
- **`--state-path` and the BNG datadir are separate, uncoupled stores by design.** The daemon is
  meant to be operable off-box — [`CTAMClientOptions`](../../../../src/crypto/ctam_client.h) is
  host:port, not a path — so co-locating them would only serve the same-machine case. Hence
  `-reindex` / `-reindex-chainstate` do not reach into CTAM state at all; ordinary reconciliation
  brings it back into line afterwards. Physical separation does not change trust: CTAM is one
  logical unit with the node, not an independently-trusted peer.
- **Snapshot load needs nothing special.** Loading a UTXO snapshot jumps the tip to *H* without
  replaying blocks *1..H*, but the headers for that range are present regardless (headers-first
  sync precedes snapshot load), so reconciliation works the same header-only way. Only a
  brand-new node bootstrapping straight from a snapshot, with no prior CTAM state, hits the
  reset+replay fallback — a one-time bootstrap cost, not a recurring one.

## Status: implemented end to end

The high-level reconciler is implemented.
[`EnsureCtamAlignedTo()`](../../../../src/node/ctam_sync.cpp) does the whole diagnose-and-act
sequence — `LastCommonAncestor`, bounded rewind, `ReplayAndCommitRun`, with reset+replay as the
catch — and [`init.cpp:2012`](../../../../src/init.cpp) calls it at startup, out of `cs_main`,
after the block index loads and before mining or inbound blocks are accepted.

Its rewind call is now the branch sequence: `CtamRestClient::Rewind()`
([`ctam_client.cpp:868`](../../../../src/crypto/ctam_client.cpp)) creates a branch, rewinds it
with both checkpoints' context sizes asserted, and commits it as a pure pop. The bounded-rewind
path is therefore live, and reset+replay is what it was designed to be — the fallback when the
fork is at height 0 or outside `rewind_usable_depth`
([`ctam_sync.cpp:125`](../../../../src/node/ctam_sync.cpp)), not the only working path.

The pruned-node hazard the design record warned about (test-side sync reading via `ReadBlock`) is
also resolved: `TestChain100Setup::SyncCtamToActiveChain` now delegates to the same function.

## What remains open

i.   **Durability granularity.** How often the daemon actually flushes sets the worst-case
     post-crash rewind distance. Treated as a CTAM-side implementation detail, but noted for
     revisiting — `fsync` can lie, not merely cost.

ii.  **A deeper rewind history would shrink the fallback — done in CTAM 0.6.0.**
     `rewind_history_depth` now defaults to 288 rather than 16: Core's `MIN_BLOCKS_TO_KEEP`, two
     days at a 10-minute target, so the CTAM rewind runway and the Core prune runway fail at the
     same depth. The fallback is correspondingly rarer. It cost ~0.5 GiB of retained overlay per
     daemon, which is why regtest pins the window back to 16 via `--rewind-history-depth`.
     Nothing here changed in BNG: this path already planned against `rewind_usable_depth`, which
     `max_backing_drift_bits` can still hold below the configured depth.

iii. **Pre-baked CTAM state alongside a UTXO snapshot.** `POST /admin/state/save` / `load` could
     make the unlucky bootstrap case cheap — ship a CTAM state dir with the snapshot instead of
     replaying headers from genesis. Future work, not needed for correctness.

iv.  **Mixed-size rewind is resolved by CTAM 0.5.0.** Resize transitions are persisted, consumed
     by the next checkpointed commit, and reversed while folding a rewind. Reconciliation can
     cross grow, shrink, and alternating size changes as one continuous runway. Plan against
     `/status.rewind_usable_depth` and assert the expected context size at both named
     checkpoints. The runway can still shorten when bounded backing retention evicts old entries;
     that is ordinary history exhaustion and falls back to reset + replay.

## See also

- [`tests.md`](tests.md) — coverage and current status
- [`persistence-n-reconciliation.md`](../../../gip/archived/GIP-0003-dual-mining-difficulty/architecture/13-startup-and-persistence.md)
  — the design record this is drawn from
- [`../OUC-004-trunk-commit-impact/README.md`](../OUC-004-trunk-commit-impact/README.md) — commits
  are what create the rewind operands this depends on, and a commit without checkpoint metadata
  clears them
