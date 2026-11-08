# BNG/Core integration status

This page is a non-normative snapshot of the BNG integration with CTAM 0.7.0. The target
state model and expected behavior live in [`README.md`](README.md). When current code and that
contract differ, the README describes the intended result and this page records the gap.

Re-walked against the tree on 2026-08-02. Every row below was checked against `src/`; the
0.5.0 client port is complete, so the "blocking regression" and the missing-stateful-verifier
sections this page used to carry are gone rather than merely updated.

## Current component mapping

BNG remains the source of truth for blockchain selection and CTAM is treated as derived state.
The current code maps responsibilities as follows:

| BNG path | Current CTAM transition | Current implementation |
|---|---|---|
| `CBlockHeader` contextual validation | Verify and forget. | `ContextualCheckBlockHeader()` checks the energy and major-work fields using the known parent, then `CheckCtamProofOfWork()` delegates digest replay to `CtamMiningBackend::VerifyHeader()`. Header acceptance does not commit. |
| Mining | Verify, keep, and commit the winner. | `CtamMiningBackend::SolveHeader()` starts and polls `/mining` with winner retention, independently replays the solved header for verification, then commits the winning branch with the next height/hash. Losing or stopped work does not move trunk. |
| Active-tip connection | Replay, keep, and commit one adopted header. | `CtamChainNotifications::BlockConnected()` calls `CtamNodeSync::CommitConnectedBlock()`. A self-mined block already represented by the trunk is a no-op; a received, validated block is replayed and committed ([`ctam_sync.cpp:265`](../../src/node/ctam_sync.cpp)). |
| Active-tip disconnection | Branch rewind, then pure-pop commit. | `CtamChainNotifications::BlockDisconnected()` calls `RewindDisconnectedBlock()` ([`ctam_sync.cpp:279`](../../src/node/ctam_sync.cpp)). Height 1 resets to the zero-block state; other single-block disconnects use one rewind operand via `Rewind()`. |
| Reorg pivot | Rewind to the fork, then one replacement commit. | `CommitReorgPivot()` ([`ctam_sync.cpp:317`](../../src/node/ctam_sync.cpp)) rewinds a branch to the fork point, hashes the first adopted block onto it, and commits *that* branch with the adopted height/hash — atomically replacing the disconnected suffix. Falls back to reset + replay when the fork is at height 0 or past `rewind_usable_depth`. |
| Startup or divergent state | Branch rewind + pure-pop commit, then replay/commit. | `init.cpp` calls `EnsureAlignedTo()` ([`ctam_sync.cpp:207`](../../src/node/ctam_sync.cpp)). It finds a common ancestor, rewinds and replays when possible, or resets and replays headers from genesis. |

`CBlockIndex` currently supplies ordered historical headers and BNG ancestry for alignment.
`CBlockHeader` supplies the serialized CTAM work and the energy, major-context, and minor-round
difficulty fields.

## Current validation and networking boundary

The CTAM digest is an additional BNG proof-of-work condition. It does not replace normal header
structure, timestamp, difficulty-schedule, block-body, transaction, or networking validation.

P2P transports BNG headers and blocks through Core's networking machinery. The CTAM daemon is
reached later from contextual proof validation, after the previous block index is known. The
earlier batch anti-DoS gate in `CheckHeadersPoW()` is a separate stateless networking concern and
cannot substitute for stateful CTAM digest replay.

## How the stateful verifier reaches a non-trunk parent

`CtamMiningBackend::VerifyHeaderOnce()` ([`ctam_miner.cpp:423`](../../src/node/ctam_miner.cpp))
is the whole of it. It never commits, never resizes, and owns only disposable branches, so it is
safe under `cs_main`. Given a candidate header and its expected parent it picks one of five
routes:

| Parent's relation to the live trunk | What the verifier does |
|---|---|
| Parent *is* the trunk checkpoint | Clone nothing; hash the candidate straight onto a fresh branch off trunk |
| Parent's branch is already retained from the previous header in this batch | Reuse it as `clone_from` — this is what makes an ordered run one lineage rather than N forks |
| Trunk is an *ancestor* of the parent (a commit landed mid-batch) | `replay_known_lineage()` rebuilds the known ancestry oldest-first on a fresh branch, chaining `clone_from` and deleting each spent branch |
| Parent is *behind* the trunk | `RewindBranch()` to the parent's checkpoint ([`:646`](../../src/node/ctam_miner.cpp)), after checking `distance <= status.rewind_usable_depth` |
| Parent is on a *divergent* side chain | `LastCommonAncestor()`, rewind the branch to it, then `replay_known_lineage()` forward along the competing lineage |

Two mechanisms hold it together:

- **The retained-lineage cache.** `g_verification_branches` is keyed by `(endpoint, parent hash)`
  and stores the branch key plus the full observed checkpoint. Branch keys restart after every
  registry clear, so a key alone never identified a generation; the cache compensated by requiring
  the height and hash to match too. **Since CTAM 0.7.0 the trunk carries a non-repeating
  `trunk_hash`** ([`state-algebra.md` §6](state-algebra.md)), so a single
  `parent_trunk_hash == trunk_hash` comparison is a sound generation check on its own and the
  three-term match collapses. A stale entry is dropped, not used.
- **Paired tip preconditions on every call.** Each hash is posted with the observed
  `expect_height` + `expect_block_hash`, so a commit landing mid-sequence returns a typed
  tip-mismatch instead of a wrong answer. `VerifyHeader()` treats that as `TRUNK_MOVED`,
  invalidates the cache for the endpoint, and rebuilds exactly once
  ([`:404`](../../src/node/ctam_miner.cpp)); a second mismatch surfaces to validation as a
  transient local-state error.

The *cannot tell* / *invalid* distinction is load-bearing and is carried in
`CtamVerificationStatus`: a header that connects to nothing we hold yields
`BRANCH_STATE_MISMATCH`, never `INVALID_HEADER`, so it must not trigger `Misbehaving()`. Only a
digest that fails `CheckHeaderProofOfWork()` against the trusted period requirement is
`INVALID_HEADER`.

## Forward catch-up

`CtamRestClient::ReplayAndCommitRun()` ([`ctam_client.cpp`](../../src/crypto/ctam_client.cpp)) is
the fast-forward described in [OUC-002](orchestration/OUC-002-branch-fast-forward/README.md). It
replays oldest-first and commits **one block at a time**: each step is hashed on its own overlay
over the trunk its predecessor committed — no `clone_from`, and no branch to delete, since a commit
clears the registry — and committed under that block's own `(height, block_hash)`. That is the
cadence the tip moves at, which is what makes a replayed chain and a mined chain report the same
`trunk_hash`
([16-trunk-hash-and-overlays.md](../gip/archived/GIP-0003-dual-mining-difficulty/architecture/16-trunk-hash-and-overlays.md)).
A context transition must be consumed by its own block's checkpoint commit; the post-commit status
check enforces that.

## Gap from the expected state

| Expected behavior | Current status |
|---|---|
| Single candidate immediately after trunk verifies without mutation. | Implemented by `VerifyHeaderOnce()`. |
| Mining retains and commits only a winning branch. | Implemented by `SolveHeader()`. |
| Adopted blocks advance trunk one checkpointed commit at a time. | Implemented by the active-tip notification path. |
| Disconnect and startup divergence reconcile from BNG ancestry. | Implemented. Both paths use the three-call branch sequence and send both checkpoints' context sizes. |
| Ordered header batches preserve one branch lineage without moving trunk. | Implemented by the `g_verification_branches` retained-lineage cache. |
| Competing side chains are evaluated from the correct common state without moving trunk. | Implemented: rewind to `LastCommonAncestor()`, then forward replay on the same branch. |
| A header whose parent is behind the trunk verifies without mutation. | Implemented by `RewindBranch()` on a disposable branch, bounded by `rewind_usable_depth`. |
| Read-only/hash calls fail closed if the trunk commits mid-sequence. | Implemented: every hash carries `expect_height` + `expect_block_hash`, and `TRUNK_MOVED` rebuilds once. |
| Reorg adoption can atomically replace a retained suffix. | Implemented by `CommitReorgPivot()`. |
| Catch-up commits at the same cadence as the tip, so its identity is reproducible. | Implemented by `ReplayAndCommitRun()`: one hash, one commit. Batching the *calls* server-side is the open follow-up (GIP-0003 STATUS X-11). |

### Still open

- **Full-chain verification as save → reset → replay → restore.** Decided, not implemented; see
  the repo `TODO` and
  [`fast-forward-vs-rewind-of-ctam-overlay.md` §8.7](../gip/archived/GIP-0003-dual-mining-difficulty/analysis/ctam-overlay-reachability.md).
  Gated on replay determinism (OP8) being settled first.
- **The startup PoW recheck** deleted from `LoadBlockIndexGuts` has not been replaced. It must
  come back as the full work check over the last N blocks via `VerifyHeader()`, bounded by
  `rewind_usable_depth`, run after `LoadBlockIndex` rather than inside the leveldb iteration.
- **The cost of committing per block is unmeasured.** One commit per block is one `save_state()`
  per block, and that write is what the per-commit figure is made of. A CTAM-side run endpoint
  applying N discrete commits with one save would remove it without changing a single link in the
  identity chain — GIP-0003 STATUS X-10 (price it) and X-11 (the endpoint).
- **Job staleness signalling.** How a mining job becomes *known-stale* to BNG is still open; see
  [OUC-004](orchestration/OUC-004-trunk-commit-impact/README.md).
- **Functional-test status.** The suite has not been re-run since the header change invalidated
  cached datadirs and persisted CTAM state. Nothing on this page should be read as a claim that
  the functional suite is green.

## Current operational constraints

- CTAM-checked validation fails closed when it cannot establish the expected state or digest.
- Trunk commit, reset, resize, and startup alignment must remain serialized for one node. A
  branch rewind mutates nothing and does not need to be; its rewind-aware commit does.
- A state-changing `POST` is not automatically retried after an ambiguous transport failure.
- Reconciliation is header-only and can use `CBlockIndex`, so it does not require historical block
  bodies on a pruned node.
- Rewind history is bounded. CTAM keeps one mixed-size runway, exposes its usable depth and
  oldest checkpoint on `/status`, and may shorten it when `max_backing_drift_bits` would be
  exceeded. Deeper divergence and the height-zero boundary use reset plus oldest-first replay.
  Plan against `rewind_usable_depth`, never against the configured `rewind_history_depth` — the
  0.6.0 default of 288 does not change that rule.
  The **height-zero** half of that is a node-side choice, not a server limit: since CTAM 0.7.2 the
  genesis commit is rewindable and `S0` is an addressable target (null `back_to_*`,
  `rewind_can_reach_s0`). What the node does with that is unverified against 0.7.2 and is tracked
  in [`../gip/GIP-0003-dual-mining-difficulty/spec/08-genesis-and-height-zero.md`](../gip/archived/GIP-0003-dual-mining-difficulty/spec/08-genesis-and-height-zero.md).
- One CTAM daemon per BNG node remains the supported state-ownership model.
