# Trunk write discipline — D3 resolved, and the work it implies

Decision record, 2026-07-28. Resolves **D3** in [`reorg-todo.md`](reorg-todo.md) and states the rule
the rest of that list assumes but never wrote down: **the CTAM trunk is written only by committed
tip movement. Validation never writes it, and never waits on it.**

Recorded in [`plan.md` §5.7](plan.md). The work items are `W1`–`W10` below — a separate list from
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

The inline shape from [`reorg-n-ctam-orchestration.md`](reorg-n-ctam-orchestration.md) §"Wiring" is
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
| [`ctam_miner.cpp:299`](../../../../../src/node/ctam_miner.cpp) | `client.EnsureContextSize(...)` inside `VerifyHeader` | A **live trunk resize from the validation path**. Branches carry their own `context_size`; [`plan.md` §5.6](plan.md) row 3 says verification never resizes |
| [`ctam_miner.cpp:303`](../../../../../src/node/ctam_miner.cpp) | `RequireCtamTrunkState(...)` inside `VerifyHeader` | Demands the trunk *be* the header's parent. Any header not extending the current tip is rejected — the single largest gap in [`integration.md`](../../../../ctam/integration.md) |
| [`ctam_miner.cpp:300`](../../../../../src/node/ctam_miner.cpp) | `CtamTrunkMatchesBlock(...)` early-`return true` | Answers "is this header valid?" by reading where the trunk sits. Harmless as a self-mined fast path, illegitimate as a validity oracle; branch-based verify makes it unnecessary |
| [`validation.cpp:113`](../../../../../src/validation.cpp) | `node::CtamMiningBackend{gArgs}` constructed per call | A fresh REST connection per header validated (`reorg-todo` item 7) |
| [`ctam_miner.cpp:286-293`](../../../../../src/node/ctam_miner.cpp) | The lock-exemption rationale | Once verification has no trunk dependency, "spurious fail-closed rejection when a commit lands mid-verify" has almost nothing left to describe (`reorg-todo` item 8 shrinks to the precondition) |

What does **not** go: the blocking REST call itself. `ContextualCheckBlockHeader` runs under
`cs_main` and the CTAM digest cannot be computed in-process, so a synchronous round-trip under the
global lock survives this cleanup. That is a real cost and it is `W4`, not something Corollary A
fixes.

## 4. Documents to update

| Document | What is stale | Item |
|---|---|---|
| [`reorg-n-ctam-orchestration.md`](reorg-n-ctam-orchestration.md) | `Status: not implemented` header; §"Wiring" proposes inline `ConnectTip`/`DisconnectTip` (withdrawn by §2 above); §"On VerifyAndCommit" predates branch rewind | `W10`, `reorg-todo` 33 |
| [`plan.md`](plan.md) | Needs §5.7 recording D3; §6 open item 1 still lists "where the resize sits relative to `cs_main` and the tip-movement hook (D3)" as open | `W10` |
| [`reorg-todo.md`](reorg-todo.md) | D3 row moves to *Resolved*; items 8, 12–16 restate against the rule; the "Decisions needed" table is now empty | `W10` |
| [`ContextualCheckBlockHeader.md`](ContextualCheckBlockHeader.md) | §"CTAM proof validation is a separate check" and §"Current code status" must state: branch-only, never commits, never resizes, no trunk-position precondition | `W10` |
| [`HasValidProofOfWork-vs-ContextualCheckBlockHeader.md`](HasValidProofOfWork-vs-ContextualCheckBlockHeader.md) | §"Recommended API ownership" and §"P2P batch verification" predate branch rewind and the node-scoped client; batch verification is now one lineage with `clone_from` (`reorg-todo` item 11) | `W10` |
| [`README.md`](README.md) | Still describes the withdrawn two-lane `nMemBits` model rather than one-PoW / alternating retarget | `reorg-todo` 33 |
| [`persistence-n-reconciliation.md`](persistence-n-reconciliation.md) | Claims "no REST surface for any of it"; CTAM has `GET /admin/state` and `POST /admin/state/save\|load` | `reorg-todo` 33 |
| [`tests/README.md`](tests/README.md) | Add the invariant tests of `W9` alongside the seven reorg scenarios | `W9` |
| [`harden-ctam-mining.md`](harden-ctam-mining.md) | Review only — §"Prerequisites" may reference the retired trunk-rewind route | `W10` |
| [`ctam/integration.md`](../../../../ctam/integration.md) | Gap table: the **Missing** rows (parent behind trunk, side chains, headers-first batches) are what `W2` closes | `reorg-todo` 34 |
| [`ctam/orchestration/README.md`](../../../../ctam/orchestration/README.md) | Status column | `reorg-todo` 34 |
| [`ctam/diagrams/lifecycle.md`](../../../../ctam/diagrams/lifecycle.md) and its [deck](../../../../ctam/diagrams/lifestory/README.md) | The *Today:* notes | `reorg-todo` 34 |

## 5. Work items

Separate from `reorg-todo.md`'s numbering; `→` marks the item there this subsumes or depends on.

**W1. Strip every trunk write out of the verification path.** Delete the three call sites in §3 from
`VerifyHeader`. Do this even before `W2` lands: a `VerifyHeader` that fails closed on an
out-of-position trunk is strictly better than one that silently resizes the live context to make
itself work.
*Done when:* no call reachable from `CheckCtamProofOfWork` can mutate trunk state or live context
size, and a test validates N side-chain headers while asserting `/status.context_size`,
`bng_height` and `bng_block_hash` are byte-identical before and after.

**W2. Implement branch-based verification.** Fork with tip preconditions → rewind to the header's
parent asserting both checkpoint sizes → hash with `clone_from` at the returned historical branch
size → release. Never commit. → `reorg-todo` 10; depends on `reorg-todo` 1, 2, 3.
*Done when:* the three **Missing** rows in [`integration.md`](../../../../ctam/integration.md) pass —
parent behind the trunk, competing side chain, headers-first batch more than one block ahead.

**W3. One client per node.** Route validation through the node-scoped client in
[`context.h:93`](../../../../../src/node/context.h). → `reorg-todo` 7.
*Done when:* zero `CtamRestClient` or `CtamMiningBackend` constructions occur per header.

**W4. Bound the round-trip that stays under `cs_main`.** Verification cannot leave the `cs_main`
window without moving the CTAM PoW check itself, so instead: connection reuse (`W3`), a hard
per-call timeout, and the failure taxonomy that distinguishes "invalid header" from "could not
evaluate" (→ `reorg-todo` 9). Separately, record a verdict in
[`HasValidProofOfWork-vs-ContextualCheckBlockHeader.md`](HasValidProofOfWork-vs-ContextualCheckBlockHeader.md)
on whether the check can be hoisted out of the lock-held path at all.
*Done when:* a dead daemon cannot stall block processing for longer than the configured timeout, and
the timeout case is distinguishable in logs and tests from a genuine PoW failure.

**W5. Make the trunk have exactly one writer.** All four legal writers — mine-commit, connect,
disconnect, reconcile — go through `CtamNodeSync` under `GetCtamTrunkMutex()`. Nothing outside it
calls commit, rewind, reset or resize.
*Done when:* a grep-level invariant holds (commit/rewind/resize routes appear in `ctam_sync.cpp` and
the mining winner path only), stated as a comment on `GetCtamTrunkMutex()` and covered by a test that
fails if verification regains a trunk call.

**W6. Ordered transition intent queue.** Capture the reorg shape where it is known and apply it
off-lock, per §2 rule 2. → `reorg-todo` 12, 14, 15.
*Done when:* a partially-applied reorg leaves the trunk on a real block of some chain, and the next
slice repairs rather than compounds; per-disconnected-block rewind operands are preserved.

**W7. Producer barrier.** Drain the queue at template build, `getblocktemplate` and `generate*`.
→ `reorg-todo` 13.
*Done when:* a template built immediately after a reorg cannot throw `RequireCtamTrunkState`.

**W8. Repair, not prevention, everywhere else.** Dirty flag plus lazy reconcile for a failed
commit-on-connect; the same path repairs a mined winner whose body is later rejected; deep rewinds
past the runway go straight to reset + replay. → `reorg-todo` 16, 17, 18, 25.
*Done when:* a running node repairs a lagging or over-advanced trunk without restart, and CTAM
problem codes survive into the repair diagnostic.

**W9. Invariant tests for the rule itself.** (a) validating headers never moves trunk or context
size — including a side-chain header at a *different* `nMajorWorkCtxSize` than the tip's; (b) a
commit landing mid-verify produces a typed `409 tip-mismatch` and a retry, never a torn result;
(c) verification during an active mining job neither cancels it nor returns
`409 mining-job-running`; (d) a non-mining node's trunk tracks the tip across connect, disconnect
and reorg. → extends `reorg-todo` 31, 32.

**W10. Documentation truth-up.** Apply §4 as each of `W1`–`W9` lands, not in a batch at the end.
→ `reorg-todo` 33, 34.

## 6. Order

```text
W1 ──────────────► W5 ──► W9
      (1,2,3) ──► W2 ──► W4
W3 ───────────────┘
W6 ──► W7 ──► W8
```

`W1`, `W3` and the queue work in `W6` are independent and can start now. `W2` is gated on the
CTAM 0.5.0 client port (`reorg-todo` items 1–3) like everything else rewind-shaped — the client
still has zero branch routes, so branch-based verification has nothing to call yet.
