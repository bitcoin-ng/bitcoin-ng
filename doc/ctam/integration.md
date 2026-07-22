# BNG/Core integration status

This page is a non-normative snapshot of the current BNG integration with CTAM 0.3.0. The target
state model and expected behavior live in [`README.md`](README.md). When current code and that
contract differ, the README describes the intended result and this page records the gap.

## Current component mapping

BNG remains the source of truth for blockchain selection and CTAM is treated as derived state.
The current code maps responsibilities as follows:

| BNG path | Current CTAM transition | Current implementation |
|---|---|---|
| `CBlockHeader` contextual validation | Verify and forget. | `ContextualCheckBlockHeader()` checks the energy and major-work fields using the known parent, then `CheckCtamProofOfWork()` delegates digest replay to `CtamMiningBackend::VerifyHeader()`. Header acceptance does not commit. |
| Mining | Verify, keep, and commit the winner. | `CtamMiningBackend::SolveHeader()` starts and polls `/mining` with winner retention, independently replays the solved header for verification, then commits the winning branch with the next height/hash. Losing or stopped work does not move trunk. |
| Active-tip connection | Replay, keep, and commit one adopted header. | `CtamChainNotifications::BlockConnected()` calls `CtamNodeSync::CommitConnectedBlock()`. A self-mined block already represented by the trunk is a no-op; a received, validated block is replayed and committed. |
| Active-tip disconnection | Administrative rewind. | `CtamChainNotifications::BlockDisconnected()` calls `RewindDisconnectedBlock()`. Height 1 resets to the zero-block state; other single-block disconnects use one rewind operand. |
| Startup or divergent state | Administrative reconcile, then replay/commit. | `init.cpp` calls `EnsureAlignedTo()`. It finds a common ancestor, rewinds and replays when possible, or resets and replays headers from genesis. |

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

## Current verification limitation

The CTAM 0.3.0 API can replay multiple ordered headers on a retained/cloned CTAM branch without
moving trunk. The current `CtamMiningBackend::VerifyHeader()` wrapper does not expose that
lineage. It creates a fresh one-shot branch, requires the trunk to equal the header's parent, and
discards the branch.

Consequently, the wrapper is correct only for a header immediately after the current trunk, or
for its already-committed shortcut. It does not provide the expected stateful verifier for:

- headers-first batches more than one block ahead of trunk;
- a late-joining or reconnecting peer delivering an ordered header run;
- competing BNG side chains whose parent state is not the current trunk;
- a multi-header evaluation that must carry one CTAM branch cursor oldest-first.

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
| Disconnect and startup divergence reconcile from BNG ancestry. | Implemented with bounded rewind and reset/replay fallback. |
| Ordered header batches preserve one branch lineage without moving trunk. | **Missing.** The one-shot verifier forks every call from trunk. |
| Competing side chains are evaluated from the correct common state without moving trunk. | **Missing at the BNG orchestration layer.** |

## Current operational constraints

- CTAM-checked validation fails closed when it cannot establish the expected state or digest.
- Trunk commit, rewind, reset, resize, and startup alignment must remain serialized for one node.
- A state-changing `POST` is not automatically retried after an ambiguous transport failure.
- Reconciliation is header-only and can use `CBlockIndex`, so it does not require historical block
  bodies on a pruned node.
- Rewind history is bounded. Deeper divergence and the height-zero boundary use reset plus
  oldest-first replay.
- One CTAM daemon per BNG node remains the supported state-ownership model.
