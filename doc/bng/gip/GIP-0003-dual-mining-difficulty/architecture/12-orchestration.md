# 12 — The controller: ordering, and what happens when it fails

**Architecture.** BNG decides the chain; the CTAM trunk follows it exactly. This document is the
ordering contract — who calls what, in what order, and what each failure does.

The rule this assumes: [`11-write-discipline.md`](11-write-discipline.md). The state objects:
[`10-trunk-and-branches.md`](10-trunk-and-branches.md). Startup:
[`13-startup-and-persistence.md`](13-startup-and-persistence.md).

---

## 1. The controller principle

**BNG is the sole controller of the CTAM daemon. The daemon has no scheduler of its own.**

Everything below follows from that. The daemon will fail closed on a conflicting instruction — that
is its job — but *reaching* a fail-closed response means two parts of BNG issued conflicting
instructions, which is a controller bug, not a condition to handle gracefully
([`14-locking.md`](14-locking.md)).

Two corollaries:

- **One daemon per node, one controller per daemon.** True in the test bootstrap; not yet stated for
  operators ([`../STATUS.md`](../STATUS.md) L-04). An operator's `curl` against a live node's daemon
  is indistinguishable from a bug.
- **The trunk lags the tip, legally, everywhere it is not explicitly closed.** Only block
  *production* needs `trunk == tip`.

## 2. Ownership

`node::CtamNodeSync` is the node-scoped owner of the trunk. Its surface is the complete set of legal
trunk mutations:

| Entry point | Shape |
|---|---|
| `CommitConnectedBlock` / `RewindDisconnectedBlock` | steady-state O(1) tip movement, idempotent |
| `CommitReorgPivot(disconnected, first_connected)` | the disconnected suffix and the first adopted block, consumed atomically |
| `RepairActiveTip()` | lazy repair after a failed async mutation, or a mined winner that never became the tip |
| `EnsureCtamAlignedTo(chainman, target, client)` | reconcile to any block-tree index: rewind and replay to the last common ancestor inside the runway, otherwise reset and replay from genesis |
| `EnsureProducerReady(required_context_size)` | the blocking producer barrier |

`CtamChainNotifications`, a `CValidationInterface`, bridges `BlockConnected` / `BlockDisconnected` /
`UpdatedBlockTip` / `ActiveTipChange` / `BlockChecked` to those. **Trunk writes therefore fire on
the validation-interface worker — never synchronously under `cs_main`, never inside consensus header
validation.**

Headers come from the block index only, so reconciliation works on a pruned node.

## 3. Why the hook is asynchronous

The alternative — inline trunk writes in `ConnectTip` / `DisconnectTip` — is **withdrawn**. It puts a
blocking REST round-trip under `cs_main` once per connected block, N times in an `InvalidateBlock`
loop, and it makes a daemon hiccup a candidate reason to fail block connection. That would promote a
derived cache to a consensus liveness dependency, which it must never be.

Failures **log and mark the derived state dirty** rather than propagating. CTAM is a derived cache,
never authoritative. Header validation stays fail-closed until repair succeeds.

## 4. Tip movement

### 4.1 Connect and disconnect

Ordinary connects are one checkpointed commit per block. Ordinary disconnects assert both historical
context sizes and rewind exactly one commit — **one rewind operand per disconnected block**. Height
1 uses a durable reset, because CTAM height zero is the null-metadata state.

### 4.2 Reorg

> **One replacement commit consumes the disconnect run plus the first adopted block. Every
> subsequent adopted block is an ordinary one-block commit.**

The pivot clones one retained branch from the observed trunk, rewinds it across the disconnected
suffix, replays the first adopted block, and commits with replacement height/hash metadata. Every
echoed rewind identity field is checked, and replay carries paired observed-trunk preconditions.

Genesis, an exhausted runway, and a context-size-changing pivot go through the general reconciler
instead.

The transition **shape** — fork point, disconnected suffix, first adopted block — is derived by
comparing CTAM's old checkpoint against BNG's already-settled active tip. Later queued callbacks are
ancestry-checked idempotent no-ops.

**Any partial failure marks the trunk dirty, leaves BNG authoritative, and is repaired from the
active tip rather than compounded.**

### 4.3 Mempool

CTAM holds no transaction state, so `MaybeUpdateMempoolForReorg` makes no CTAM call. Its synchronous
repair may finish before the asynchronous trunk writer; the producer barrier is the sole coupling.

## 5. The producer barrier

The one place that requires `trunk == tip`. `EnsureCtamProducerReady` runs at exactly three entry
points — `generateBlocks()`, `generateblock()`, `getblocktemplate()` — and asserts `cs_main` is
**not** held.

In order:

1. drain queued validation-interface callbacks;
2. reconcile the trunk to the active tip, off `cs_main`;
3. compute `GetNextCtamMajor()` from a stable active tip and call `POST /admin/context-size` so the
   next child's size is prepared;
4. re-check that the tip did not move underneath the off-lock barrier — **retry if it did**, rather
   than stacking a resize onto the wrong parent.

It accepts at most one already-prepared transition for the same required size and refuses to stack
or replace unattached transitions. Failure surfaces as an RPC error, loudly.

`SolveHeader` no longer aligns or resizes. It checks the template parent and the prepared trunk,
mines on the new-size branch, and requires the winning checkpoint to consume
`pending_context_resizes`. **Difficulty is set first; mining starts second.**

## 6. Epoch boundaries

The retarget block owns the transition:

```text
resize  →  trunk still names the parent, pending_context_resizes == 1
hash    →  the epoch's first block is hashed on a branch at the NEW size
commit  →  its checkpointed commit consumes the transition
```

Verification must not consume one — **no commit inside `ContextualCheckBlockHeader`.**

## 7. Mining job lifecycle

**A tip change cancels. Nothing else interrupts.**

Mining always runs on a *branch*; resize acts on the live *trunk*. CTAM fails the overlap closed with
`409 mining-job-running` because the worker holds its base branch outside the branch map. But the
overlap is **never a dilemma**: BNG needs a resize only when the next block's difficulty changed, and
that only happens when the tip moved — so a job that blocks a resize is a job whose tip is already
gone.

The rule is the ordinary miner rule, with no epoch-specific case:

> Tip moves → stop the job, take the new tip, set the difficulty it implies (resize if
> `nMajorWorkCtxSize` changed), start a fresh job.

Identical whether the tip moved because a peer's block arrived or because the chain crossed an epoch
boundary. All work in flight at that moment is work on a block that will never be accepted; there is
nothing to wait for and nothing worth preserving. **BNG owns the cancellation** — it is the only
party that knows the tip moved. `ActiveTipChange` increments the mining generation synchronously,
without REST I/O; the worker observes it, submits `POST /mining/{job_id}/stop`, polls to a terminal
state, and releases its guard before the tip applier or producer barrier continues.

A running job is in exactly one of three conditions. **There is no fourth state to design for:**

| Condition | Response |
|---|---|
| Tip moved | Cancel it. It is mining a block that can no longer be accepted |
| Running and progressing (`running`, `attempts` climbing) | **Let it finish.** Do not start a second job, do not disturb it |
| Unresponsive — daemon silent, or a job never reaches a terminal status | **A bug.** Fail loudly with the CTAM diagnostic; there is a backend fault with a trail in the daemon's logs |

So BNG does not restart mining for a better template, a fee bump, or a timer. A "stale job" that is
neither cancelled nor progressing is a zombie, and treating it as an expected condition would hide
the fault. Resize does **not** retry `mining-job-running`; reaching that response is a loud
orchestration failure.

*When polling:* `attempts` reconciles at 1024-nonce chunk boundaries, so a flat reading across one
short interval is not evidence of death. The liveness window must exceed a chunk.

## 8. Repair, not prevention

Every asynchronous mutation failure sets a dirty flag; `UpdatedBlockTip` and the producer barrier
lazily reconcile to the active tip. The original typed `CtamRestError` diagnostic is logged before
repair. An unavailable daemon makes the **producer** RPC fail loudly, while validation continues to
fail closed.

Two cases are worth naming because they are invisible otherwise:

- **A rejected mined body.** Mining is the one writer that commits *early*, before full body
  validation, so `BlockChecked` must repair a winner whose body is later rejected.
- **An unsubmitted mined winner.** `generateblock submit=false` leaves CTAM one block ahead of BNG.
  The producer barrier restores the active BNG checkpoint before returning a template.

## 9. Preconditions on the wire

Every trunk-derived branch or hash request sends the observed paired `expect_height` /
`expect_block_hash`. **These do not describe the block being produced** — that is unknowable at
request time. They assert the **trunk's committed checkpoint**, the `bng_height` / `bng_block_hash`
pair from `/status`. A mismatch is `409 tip-mismatch`; an unlabelled trunk is also a 409.

The names invite the wrong reading and are due to be changed ([`../STATUS.md`](../STATUS.md) X-06).
This is a fail-closed consensus precondition, and a name that invites the wrong reading is how it
ends up sent with the wrong value or omitted as meaningless.

A typed `409 tip-mismatch` invalidates retained verification lineages and causes **one** explicit
rebuild from fresh status. A second mismatch is returned as `TRUNK_MOVED`, which is why validation
sees it as "our problem" rather than "retry".

## 10. The one unsupported topology

A single daemon tracks the **active** chainstate only. `BlockConnected` skips
`ChainstateRole::BACKGROUND`.

`POST /admin/state/load` gives an assumeutxo snapshot jump a cheap path to a matching trunk: ship a
warmed state directory alongside the snapshot, pass the snapshot's height and hash as the paired
preconditions so a mismatched pair of artifacts fails closed rather than producing a
plausible-looking wrong trunk, and launch the daemon pointed at the staging directory. The load
adopts the stored context size, which is correct here — the baked trunk's size is the snapshot
height's `nMajorWorkCtxSize`, not the live one.

But simultaneous BACKGROUND revalidation would need a **second independent CTAM state machine**.
That is a documented unsupported topology, not a silent partial sync
([`../STATUS.md`](../STATUS.md) X-05). BNG cannot derive CTA-SHA256 state from a UTXO file, so the
warmed directory must be distributed with and selected alongside the snapshot.
