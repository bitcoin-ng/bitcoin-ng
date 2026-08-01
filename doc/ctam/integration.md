# BNG/Core integration status

This page is a non-normative snapshot of the BNG integration with CTAM 0.6.0. The target
state model and expected behavior live in [`README.md`](README.md). When current code and that
contract differ, the README describes the intended result and this page records the gap.

> **Stale as of 2026-08-02 — the gap analysis below predates the client port and was not
> re-verified during the 0.6.0 doc refresh.** Spot-checked against the tree, at least these
> claims are now false: `CtamRestClient::Rewind()` is the three-call branch sequence, not
> `admin/trunk/rewind` ([`ctam_client.cpp:868`](../../src/crypto/ctam_client.cpp)); both
> `CreateBranch()` and the CXOR path send `expect_height` (`:626`, `:665`); and
> `VerifyHeader()` does rewind a branch to a historical parent
> ([`ctam_miner.cpp:646`](../../src/node/ctam_miner.cpp)), as does `ctam_sync.cpp:361`.
> Treat the "Blocking regression" and "Gap from the expected state" sections as unverified
> until someone re-walks each row against the code. Nothing here is affected by the 0.6.0
> rewind-depth change itself.

## Current component mapping

BNG remains the source of truth for blockchain selection and CTAM is treated as derived state.
The current code maps responsibilities as follows:

| BNG path | Current CTAM transition | Current implementation |
|---|---|---|
| `CBlockHeader` contextual validation | Verify and forget. | `ContextualCheckBlockHeader()` checks the energy and major-work fields using the known parent, then `CheckCtamProofOfWork()` delegates digest replay to `CtamMiningBackend::VerifyHeader()`. Header acceptance does not commit. |
| Mining | Verify, keep, and commit the winner. | `CtamMiningBackend::SolveHeader()` starts and polls `/mining` with winner retention, independently replays the solved header for verification, then commits the winning branch with the next height/hash. Losing or stopped work does not move trunk. |
| Active-tip connection | Replay, keep, and commit one adopted header. | `CtamChainNotifications::BlockConnected()` calls `CtamNodeSync::CommitConnectedBlock()`. A self-mined block already represented by the trunk is a no-op; a received, validated block is replayed and committed. |
| Active-tip disconnection | Branch rewind, then pure-pop commit. | `CtamChainNotifications::BlockDisconnected()` calls `RewindDisconnectedBlock()`. Height 1 resets to the zero-block state; other single-block disconnects use one rewind operand. **Broken against CTAM 0.5.0** — see below. |
| Startup or divergent state | Branch rewind + pure-pop commit, then replay/commit. | `init.cpp` calls `EnsureAlignedTo()`. It finds a common ancestor, rewinds and replays when possible, or resets and replays headers from genesis. **Rewind path broken against CTAM 0.5.0** — see below. |

`CBlockIndex` currently supplies ordered historical headers and BNG ancestry for alignment.
`CBlockHeader` supplies the serialized CTAM work and the energy, major-context, and minor-round
difficulty fields.

## Blocking regression: the client still calls a retired route

CTAM 0.4.0 removed `POST /admin/trunk/rewind`; CTAM 0.5.0 keeps the replacement branch API and
adds required context-size assertions. The C++ client has not been ported:

| Site | What it does | Against a 0.5.0 daemon |
|---|---|---|
| [`ctam_client.cpp:686`](../../src/crypto/ctam_client.cpp) | `CtamRestClient::Rewind()` posts to `admin/trunk/rewind` and requires `old_height`, `new_height`, `applied_entries`, `remaining_rewind_depth` in the response | 404; no such route |
| [`ctam_sync.cpp:108`](../../src/node/ctam_sync.cpp) | startup alignment when CTAM is ahead of the BNG tip | falls through to reset + full replay at best |
| [`ctam_sync.cpp:206`](../../src/node/ctam_sync.cpp) | `RewindDisconnectedBlock()`, the steady-state single-block disconnect | disconnect cannot undo the CTAM commit |

The replacement is three calls — `POST /branches`, `POST /branches/{key}/rewind`,
`POST /branches/{key}/commit` — with a different request shape (`tip_*` / `back_to_*`, including
both checkpoints' context sizes) and a different response shape (`overlay_entries`, `ctx_seed`,
`context_size`, `rewind_depth` on the rewind; the commit returns the ordinary
`{"status": "committed"}`). Porting notes:

- **Assert the tip.** The rewind request states the caller's belief about the live tip and is
  rejected if it is stale. That is a feature — it converts the commit-lands-mid-sequence race
  into a `409` rather than a wrong-depth answer — but it means the client must read `/status`
  first and be able to retry.
- **Move the mining check.** Whatever guarded the old rewind against a running job must now guard
  the *commit*. Building the branch is safe while mining.
- **Check the live runway before jumping.** Use `/status.rewind_usable_depth` and its oldest
  checkpoint fields. CTAM 0.5.0 traverses context-size changes, but bounded backing retention can
  evict older history.
- **Do not reuse a rewound branch across a commit.** Like every branch, it dies when the trunk
  moves.
- **Distinguish pure pop from replacement reorg.** An untouched rewind branch committed without
  metadata moves back. A mutated rewind branch requires replacement height/hash metadata and
  atomically replaces the old suffix.

The port also *adds* a capability the client currently lacks — see the next section.

## Current validation and networking boundary

The CTAM digest is an additional BNG proof-of-work condition. It does not replace normal header
structure, timestamp, difficulty-schedule, block-body, transaction, or networking validation.

P2P transports BNG headers and blocks through Core's networking machinery. The CTAM daemon is
reached later from contextual proof validation, after the previous block index is known. The
earlier batch anti-DoS gate in `CheckHeadersPoW()` is a separate stateless networking concern and
cannot substitute for stateful CTAM digest replay.

## Current verification limitation

The CTAM 0.5.0 API can replay multiple ordered headers on a retained/cloned CTAM branch without
moving trunk. The current `CtamMiningBackend::VerifyHeader()` wrapper does not expose that
lineage. It creates a fresh one-shot branch, requires the trunk to equal the header's parent, and
discards the branch.

Consequently, the wrapper is correct only for a header immediately after the current trunk, or
for its already-committed shortcut. It does not provide the expected stateful verifier for:

- headers-first batches more than one block ahead of trunk;
- a late-joining or reconnecting peer delivering an ordered header run;
- competing BNG side chains whose parent state is not the current trunk;
- a multi-header evaluation that must carry one CTAM branch cursor oldest-first;
- a header whose parent is *behind* the trunk, which branch rewind makes reachable.

The last one is new. Until 0.4.0 the only way to reach an earlier state was to move the trunk
there, which validation is not entitled to do — so "verify against `[p-k]`" had no implementation
at all. `POST /branches/{key}/rewind` gives it one that mutates nothing, and combining it with the
existing forward replay covers the side-chain case too: rewind to the common ancestor, then replay
the competing headers on that same branch without committing. See
[OUC-001](orchestration/OUC-001-branch-rewinding/README.md).

This is BNG client orchestration missing above an already-capable daemon state model. The fix must
carry or reconstruct the correct CTAM branch lineage; it must not move trunk during speculative
header validation. See [`ctam-branches-vs-trunk.md`](ctam-branches-vs-trunk.md) and the B2 analysis
in [`broken_tests.md`](../../broken_tests.md).

## Gap from the expected state

| Expected behavior | Current status |
|---|---|
| Single candidate immediately after trunk verifies without mutation. | Implemented by the one-shot `VerifyHeader()` path. |
| Mining retains and commits only a winning branch. | Implemented by `SolveHeader()`. |
| Adopted blocks advance trunk one checkpointed commit at a time. | Implemented by the active-tip notification path. |
| Disconnect and startup divergence reconcile from BNG ancestry. | Implemented, but **broken against 0.5.0**: both paths call the retired `admin/trunk/rewind` and do not send context-size assertions. |
| Ordered header batches preserve one branch lineage without moving trunk. | **Missing.** The one-shot verifier forks every call from trunk. |
| Competing side chains are evaluated from the correct common state without moving trunk. | **Missing at the BNG orchestration layer.** The daemon primitives now exist. |
| A header whose parent is behind the trunk verifies without mutation. | **Missing.** No caller uses `POST /branches/{key}/rewind`. |
| Read-only/hash calls fail closed if the trunk commits mid-sequence. | **Missing.** CTAM 0.5.0 accepts `expect_height` + `expect_block_hash`, but the client sends neither. |
| Reorg adoption can atomically replace a retained suffix. | **Missing.** The client has no dirty-rewind replacement commit flow. |

## Current operational constraints

- CTAM-checked validation fails closed when it cannot establish the expected state or digest.
- Trunk commit, reset, resize, and startup alignment must remain serialized for one node. A
  branch rewind mutates nothing and does not need to be; its rewind-aware commit does.
- A state-changing `POST` is not automatically retried after an ambiguous transport failure.
- Reconciliation is header-only and can use `CBlockIndex`, so it does not require historical block
  bodies on a pruned node.
- Rewind history is bounded. CTAM 0.5.0 keeps one mixed-size runway, exposes its usable depth and
  oldest checkpoint on `/status`, and may shorten it when `max_backing_drift_bits` would be
  exceeded. Deeper divergence and the height-zero boundary use reset plus oldest-first replay.
- One CTAM daemon per BNG node remains the supported state-ownership model.
