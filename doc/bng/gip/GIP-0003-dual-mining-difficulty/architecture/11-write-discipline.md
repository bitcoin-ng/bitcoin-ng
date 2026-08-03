# 11 — Trunk write discipline

**Architecture.** Who may move the CTAM trunk, and why verification never does.

Originally a decision record, 2026-07-28. Resolves **D3** in [`reorg-todo.md`](../archive/reorg-todo.md) and states the rule
the rest of that list assumes but never wrote down: **the CTAM trunk is written only by committed
tip movement. Validation never writes it, and never waits on it.**

Recorded in [`plan.md` §5.7](../rationale/decisions.md). The work items are `W1`–`W10` below — a separate list from
`reorg-todo.md`'s `1`–`35`, cross-referenced where they overlap.

## 1. The rule

> **The CTAM trunk is a mirror of BNG's active chain, written once per tip movement. The only paths
> that may mutate it are: committing a self-mined winner, connecting a block, disconnecting a block,
> and startup/repair reconciliation. Every other CTAM interaction runs on a branch and is
> discarded.**

**Corollary A — verification is pure.** `CheckCtamProofOfWork` / `VerifyHeader` fork a branch,
rewind it to the header's parent, hash there, read the digest, release the branch. No commit, no
resize, no dependency on where the trunk happens to be sitting. Verifying a header is throwaway work
by construction: most headers checked are headers that will never be adopted.

**Corollary B — throwaway work needs no lock.** A branch is a sparse overlay over one trunk
generation, so the only coordination it needs is the fail-closed generation precondition
(`expect_height` / `expect_block_hash`) and a rebuild on `409 tip-mismatch`. Optimistic concurrency,
not mutual exclusion — correct precisely because the discarded work is cheap to redo. No verifier
takes `GetCtamTrunkMutex()`, and no verifier's correctness depends on the trunk not moving under it.

**Corollary C — "the trunk moves when we mine" is the motivating case, not the whole rule.** A node
that never mines still advances its trunk, because connecting a peer's block is the same tip
movement; stated as *only* mining, a non-mining node's trunk would sit at genesis forever. The rule
is **committed tip movement**, of which mining a winner is the one instance that commits *early* —
before full body validation ([`ctam_miner.cpp:260`](../../../../../src/node/ctam_miner.cpp)) — and
therefore the one that needs a repair path when the body is later rejected (`reorg-todo` item 18).

## 2. D3, as an instruction

**Keep the asynchronous validation-interface hook. Do not move trunk writes inline into
`ConnectTip` / `DisconnectTip`.**

The inline shape from [`reorg-n-ctam-orchestration.md`](12-orchestration.md) §"Wiring" is
withdrawn: it puts a blocking REST round-trip under `cs_main`, once per connected block and N times
in an `InvalidateBlock` loop, and it makes a daemon hiccup a candidate reason to fail block
connection — promoting a derived cache to a consensus liveness dependency.

But the *premise* of the original question dissolves once Corollary A lands. D3 was framed as "how
hot must the trunk be kept for validation to work", and under branch-based verification **validation
does not read the trunk at all**. What remains needing `trunk == tip` is block *production* only.
So the resolved shape is four rules:

1. **The validation-interface subscriber stays the only steady-state writer.**
   `CtamChainNotifications` ([`ctam_sync.h:76`](../../../../../src/node/ctam_sync.h)) keeps its
   `BlockConnected` / `BlockDisconnected` overrides, on the VI worker thread, `!cs_main`.
2. **Record the transition under `cs_main`, apply it asynchronously.** The VI stream delivers
   already-applied events with no transition shape attached. Capture the shape (fork point,
   disconnect list, connect list) into a BNG-owned ordered queue at the point it is known, and drain
   it off-lock. No I/O under the lock; full shape available to the applier. This is what makes
   `reorg-todo` item 14's replacement commit usable and a partially-applied reorg repairable rather
   than compounding.
3. **Producers wait explicitly; the barrier is theirs.** `SolveHeader`'s `RequireCtamTrunkState`
   ([`ctam_miner.cpp:170-172`](../../../../../src/node/ctam_miner.cpp)) is the only real consumer of
   `trunk == tip`. Drain the queue at template build, `getblocktemplate` and `generate*`
   (`reorg-todo` item 13). The lag window is legal everywhere it is not explicitly closed.
4. **Consumers never wait.** No verification path may block on trunk convergence, assert trunk
   position, or trigger reconciliation. A header whose parent is behind the trunk, on a side chain,
   or several blocks ahead is verified by rewinding a *branch*, not by moving the trunk to meet it.

## 3. What this deletes

| Where | What goes | Why |
|---|---|---|
| [`ctam_miner.cpp:299`](../../../../../src/node/ctam_miner.cpp) | `client.EnsureContextSize(...)` inside `VerifyHeader` | A **live trunk resize from the validation path**. Branches carry their own `context_size`; [`plan.md` §5.6](../rationale/decisions.md) row 3 says verification never resizes |
| [`ctam_miner.cpp:303`](../../../../../src/node/ctam_miner.cpp) | `RequireCtamTrunkState(...)` inside `VerifyHeader` | Demands the trunk *be* the header's parent. Any header not extending the current tip is rejected — the single largest gap in [`integration.md`](../../../../ctam/integration.md) |
| [`ctam_miner.cpp:300`](../../../../../src/node/ctam_miner.cpp) | `CtamTrunkMatchesBlock(...)` early-`return true` | Answers "is this header valid?" by reading where the trunk sits. Harmless as a self-mined fast path, illegitimate as a validity oracle; branch-based verify makes it unnecessary |
| [`validation.cpp:113`](../../../../../src/validation.cpp) | `node::CtamMiningBackend{gArgs}` constructed per call | A fresh REST connection per header validated (`reorg-todo` item 7) |
| [`ctam_miner.cpp:286-293`](../../../../../src/node/ctam_miner.cpp) | The lock-exemption rationale | Once verification has no trunk dependency, "spurious fail-closed rejection when a commit lands mid-verify" has almost nothing left to describe (`reorg-todo` item 8 shrinks to the precondition) |

What does **not** go: the blocking REST call itself. `ContextualCheckBlockHeader` runs under
`cs_main` and the CTAM digest cannot be computed in-process, so a synchronous round-trip under the
global lock survives this cleanup. That is a real cost and it is `W4`, not something Corollary A
fixes.

## 4. Status of the cleanup this implied

The rule came with a ten-item work list (`W1`–`W10`) and a table of documents to truth up. Both are
retired: the documentation pass was superseded by the 2026-08-03 restructure, and the work items
that are still open live in [`../STATUS.md`](../STATUS.md) under permanent ids —

| Was | Now |
|---|---|
| `W1` the trunk-position fast path in `VerifyHeader` | **O-01** — the one deletion target still present, and pinned by a test, so it is a standing decision rather than an oversight |
| `W2` branch-based verification | landed |
| `W3` one client per node | landed |
| `W4` bound / hoist the round-trip under `cs_main` | **L-05** — the verdict was never written down |
| `W5` exactly one trunk writer | invariant holds; **O-02** for the missing comment and route test |
| `W6` ordered transition intent queue | **O-03** — unverified; no queue found by grep |
| `W7` producer barrier | landed at all three entry points |
| `W8` repair, not prevention | landed |
| `W9` invariant tests | (a) (b) landed; (c) (d) are **O-04**, **O-05** |
| `W10` documentation truth-up | superseded by the restructure |

The deletions in §3 are all done except the third row. Two of the three call sites named there no
longer exist in the verification path at all, and the per-call backend construction is gone — the
backend is node-scoped.
