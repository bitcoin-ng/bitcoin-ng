# 14 — Locking: CTAM mining, hashing, and trunk mutation

**Architecture / review note. Not normative.**
Reviewed against the code on 2026-08-03; **no code has changed for any of it**.

It It collects what is scattered, states
one rule we want to hold, and lists what is left to do.

Scope is only the BNG-added CTAM work: mining a block, hashing a header, and
moving the trunk. Core's own `cs_main` discipline is inherited and not reviewed
here.

Everything below was checked against the code on 2026-08-03. Where a claim comes
from an older document and was not re-checked, it says so.

---

## 1. Where the lock material lives

Nothing here is new writing. It is scattered across seven places and this table
is the index.

| Document | What it holds | Use it for |
|---|---|---|
| [`doc/bng/consensus-rules.md`](../../../consensus-rules.md) | The normative rules. §3 no-lock operations, §4 lock-required operations, §5 BNG lock inventory, §6 CTAM server locks, §7 lock ordering, §8 where the code deviates | The answer, when there is one |
| [`doc/bng/diagrams/lock-analysis/README.md`](../../../diagrams/lock-analysis/README.md) | The evidence. 643 `cs_main` mentions vs 204 real acquisitions, per-file matrix, the two call trees, §6 limits of the tooling | Checking a claim, or re-running the census |
| [`doc/bng/diagrams/lock-analysis/w4-lock-scope/`](../../../diagrams/lock-analysis/w4-lock-scope/README.md) | The same finding as 9 diagrams | Explaining it to someone |
| [`doc/bng/diagrams/lock-analysis/note.md`](../../../diagrams/lock-analysis/note.md) | Short summary of the census | Quick recall |
| [`trunk-write-discipline.md`](11-write-discipline.md) | Corollary A/B: only four operations may move the trunk; throwaway branch work needs no lock. §2's four rules for the async applier | The trunk-mutation side |
| [`open-work-items-post-reorg.md`](../STATUS.md) §W4 | "Bound the round-trip that stays under `cs_main`" — mechanics landed, verdict never written | The open decision |
| [`GetPowHash-contract.md`](../spec/03-block-identity.md) §2.2 | What produces `TRUNK_MOVED` on the hashing path | The hashing side |
| [`reorg-n-ctam-orchestration.md`](12-orchestration.md), [`persistence-n-reconciliation.md`](13-startup-and-persistence.md) | Orchestration and the derived-cache contract | Why commits are async |

Two scripts reproduce the census, no dependencies beyond CPython 3:
[`csmain.py`](../../../diagrams/lock-analysis/csmain.py) and
[`tree.py`](../../../diagrams/lock-analysis/tree.py).

---

## 2. The locks that exist

Four, plus one counter. This is the whole set on the CTAM path.

| Lock | Declared | Held by |
|---|---|---|
| `cs_main` | Core | Header/block processing, for a whole batch |
| `GetCtamTrunkMutex()` | [`ctam_miner.h`](../../../../../src/node/ctam_miner.h) | Every trunk mutation, and the miner |
| `GetCtamVerificationGenerationMutex()` | [`ctam_miner.h`](../../../../../src/node/ctam_miner.h) | One whole hash call ([`ctam_miner.cpp:436`](../../../../../src/node/ctam_miner.cpp)) |
| `m_transport_mutex` | [`ctam_client.cpp:570`](../../../../../src/crypto/ctam_client.cpp) | Every REST call |
| `g_ctam_tip_generation` (atomic, not a lock) | [`ctam_miner.cpp:101`](../../../../../src/node/ctam_miner.cpp) | Bumped on tip change; **read only by mining** |

Nesting on the hashing path:

```text
cs_main -> generation mutex -> transport mutex -> socket
```

### 2.1 The asymmetry

This is the finding the whole lock analysis exists to state.

| Path | Changes shared state? | Holds `cs_main` across REST? |
|---|---|---|
| Hashing a header — forks a branch, hashes, deletes it | **no** | **yes**, for the whole batch |
| Committing the trunk — moves the checkpoint, kills every branch | **yes** | **no**, two instructions |

The read-only path holds the global lock longer than the destructive one.

The destructive path releases `cs_main` because it can: validation-interface
callbacks run on a background thread that never holds it
([`ctam_sync.cpp:498`](../../../../../src/node/ctam_sync.cpp)).

### 2.2 So `cs_main` does not protect the trunk

Easy to get backwards, so state it directly.

The trunk lives in the **daemon**. `cs_main` is a lock in **our process**. Every
trunk-mutating entry point is declared `LOCKS_EXCLUDED(cs_main)`
([`ctam_sync.h:36,53,64,69,75`](../../../../../src/node/ctam_sync.h)) — they run
specifically on a thread that does *not* hold it.

**Holding `cs_main` while hashing excludes nothing on the CTAM side.**

---

## 3. Why hashing can see `TRUNK_MOVED` today

Hashing takes only the generation mutex. Most trunk mutators take only the trunk
mutex. Disjoint sets, so they can run at the same time.

The window is small and exact. Inside one hash call:

1. read `client.Status()` ([`ctam_miner.cpp:449`](../../../../../src/node/ctam_miner.cpp))
2. a mutator moves the trunk on the validation-interface thread
3. `POST /branches` sends `expect_height` / `expect_block_hash` from the stale
   status ([`ctam_miner.cpp:453`](../../../../../src/node/ctam_miner.cpp))
4. daemon answers `409 tip-mismatch`
5. mapped to `TRUNK_MOVED` ([`ctam_miner.cpp:712`](../../../../../src/node/ctam_miner.cpp))

The paired precondition is doing its job: it turns the race into a typed error
instead of a wrong digest. But it should not be firing at all.

### 3.1 Who can move the trunk under us

| Producer | Takes generation mutex? | Can race hashing? |
|---|---|---|
| `CommitConnectedBlock`, steady-state path ([`ctam_sync.cpp:234`](../../../../../src/node/ctam_sync.cpp)) | **yes** | no |
| Miner's winner commit ([`ctam_miner.cpp:335`](../../../../../src/node/ctam_miner.cpp)) | **yes** | no |
| `CommitConnectedBlock`, dirty path ([`ctam_sync.cpp:222`](../../../../../src/node/ctam_sync.cpp)) | no | **yes** |
| `EnsureAlignedTo` ([`ctam_sync.cpp:207`](../../../../../src/node/ctam_sync.cpp)) | no | **yes** |
| `RewindDisconnectedBlock`, `CommitReorgPivot`, `RepairActiveTip`, `EnsureProducerReady` | no | **yes** |
| Another client on the same endpoint | n/a | **yes**, outside our process |
| A retained branch key stranded by an earlier commit, or a daemon restart | n/a | no — surfaces on the *next* call |

The first two rows are the proof the fix works: they already cross `cs_main`,
take the generation mutex, and then commit. That is what keeps a header batch's
retained lineage alive between two headers. The other mutators simply never got
the same treatment.

Note that every mutator *does* already call
`InvalidateCtamVerificationBranches` ([`ctam_sync.cpp:211,225,266,303,309,336,355,396,438`](../../../../../src/node/ctam_sync.cpp)).
Stale retained keys are handled. The unhandled part is the in-flight call.

### 3.2 Mining already has the fence that hashing lacks

`g_ctam_tip_generation` is bumped on every tip change
([`ctam_sync.cpp:495`](../../../../../src/node/ctam_sync.cpp)) and the miner reads
it three times to abandon a stale job
([`ctam_miner.cpp:246,256,271,341`](../../../../../src/node/ctam_miner.cpp)).

Hashing never reads it. Mining knows when the controller moved under it. Hashing
finds out from a `409`.

---

## 4. The rule we want

> **`TRUNK_MOVED` must never come out of hashing a header.**

The reason is not performance. It is that BNG is the **controller** of the CTAM
daemon. BNG decides when the trunk moves. If hashing gets `TRUNK_MOVED`, two
parts of BNG issued conflicting instructions to a daemon that has no scheduler of
its own. That is our bug, not a daemon condition to handle.

Restated as a contract:

- The daemon has one controller: this node.
- The controller does not race itself.
- `409 tip-mismatch` is a **safety net**, not a control-flow path. It should stay
  in the code and should never fire.
- If it fires anyway, the only honest causes left are outside our control: a
  second client on the endpoint, or a daemon restart. Both should be **loud**,
  not routine.

### 4.1 What has to change

Two mechanisms, split by cost. Long mutations cannot take a lock that `cs_main`
waits behind, so they get different treatment.

**(1) Cheap mutators take the generation mutex.** `RewindDisconnectedBlock`,
`CommitReorgPivot`, `RepairActiveTip` and `CommitConnectedBlock`'s dirty path are
O(1) trunk moves. Give them the same `cs_main` → generation mutex → trunk mutex
order the steady-state commit already uses. That closes the window with no new
machinery.

**(2) Expensive mutators announce themselves instead.** `EnsureAlignedTo`,
`EnsureProducerReady`'s reconcile and `-ctamverifychain` are `O(chain length)`.
They must **not** take the generation mutex — `cs_main` would sit behind a full
replay. Instead they set a "realigning" flag. Hashing checks the flag first and
returns `BRANCH_STATE_MISMATCH` immediately, with no REST call.

That is a better answer than today's anyway. Right now a hash during a realign
does a round-trip and gets a `409`. Under (2) it costs nothing and says the
honest thing: *cannot tell, ask again*.

These are also the points where the node is already not processing headers
normally — startup, the producer barrier, or after a failure — so failing fast
costs nothing real.

**(3) One daemon, one controller.** Already the rule for tests
(`test/ctam/ctam_server_bootstrap.py`). It needs to be written into the operator
docs too, because an operator's `curl` against a live node's daemon is
indistinguishable from the race we are removing.

### 4.2 What this does not fix

Honest list.

- A daemon restart still strands retained keys. It surfaces on the next call as
  `branch-orphaned` / `branch-not-found`, and the existing rebuild-once
  ([`ctam_miner.cpp:404`](../../../../../src/node/ctam_miner.cpp)) already absorbs
  it. Not concurrency.
- `TRUNK_MOVED` stays in the status enum. Removing it would mean claiming the
  case is impossible, and it is not — only that *we* stop causing it.
- The `cs_main` window itself is untouched. That is `W4` and a separate
  decision (§5).
- **None of this is measured.** No number here says the window is ever actually
  hit in a running node. The case for fixing it is that the invariant is
  currently false, not that a bug was observed.

---

## 5. The `W4` decision is still open

Everything above is about *correctness under concurrency*. `W4` is a different
question: should the CTAM round-trip be under `cs_main` at all?

Status per [`open-work-items-post-reorg.md`](../STATUS.md): the
mechanics landed (connection reuse, per-call timeout, five-way failure taxonomy).
The verdict was never written down.

What the analysis established, and what §4 above does not change:

- `ContextualCheckBlockHeader` needs `cs_main` for its **retarget math**, which
  walks `m_block_index`. The CTAM round-trip was added inside that function and
  inherited the lock by position, not because it needs it.
- One function is doing two jobs at two altitudes: a stateless digest check that
  needs no chainstate, and a lineage reconstruction that walks `GetAncestor` /
  `LastCommonAncestor` and does need the map held still.
- The lock-free prefilter slot already exists and is stubbed:
  `HasValidProofOfWork` ([`validation.cpp:4173`](../../../../../src/validation.cpp))
  runs with no lock and passes an all-zeros digest because it has no parent
  lineage.
- The snapshot-under-lock, replay-off-lock shape is already in the tree on the
  commit side ([`ctam_sync.cpp:165`](../../../../../src/node/ctam_sync.cpp)).

One thing to keep if the check is ever hoisted: `cs_main` is currently acting as
a **gate, not a guard**. Because `ProcessNewBlockHeaders` holds it across a whole
batch, a commit cannot clear the retained verification lineage mid-batch. Any
hoist must preserve that or give it up deliberately.

Note that §4.1(1) makes that gate explicit instead of accidental. If every
mutator takes the generation mutex, the batch is protected by the generation
mutex directly and no longer depends on `cs_main` scope. That removes one
argument against hoisting.

---

## 6. The work this implies

Eight items, ids preserved, in [`../STATUS.md`](../STATUS.md): **L-01**…**L-08**. Ordered there as
correctness first (L-01 to L-03), then the open `W4` decision (L-05), then cleanup.

Two things to carry over rather than rediscover:

- **L-01 to L-03 are correctness, not performance.** The case for fixing them is that the invariant
  in §4 is currently false, not that a bug was observed.
- **Nothing in this document is a measurement.** No number here says the window in §3 is ever
  actually hit in a running node, and the earlier claim that the `cs_main` round-trip caused RPC
  timeouts was asserted without evidence and retracted. Anything about lock *scope* needs a
  benchmark first (**L-07**).

## 7. Related

- [`GetPowHash-contract.md`](../spec/03-block-identity.md) — when a header may be hashed.
  §2.2 is the hashing-side view of §3 here.
- [`trunk-write-discipline.md`](11-write-discipline.md) — who may move the
  trunk.
- [`open-work-items-post-reorg.md`](../STATUS.md) — `W4`.
- [`doc/bng/consensus-rules.md`](../../../consensus-rules.md) — the normative
  rules this note feeds.
