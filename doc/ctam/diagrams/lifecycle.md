# The life of a block, in CTAM calls

The other pages here each take one cut through the system: [`README.md`](../README.md) states the
contract, [`ctam-branches-vs-trunk.md`](../ctam-branches-vs-trunk.md) the model,
[`state-algebra.md`](../state-algebra.md) the algebra, [`orchestration/`](../orchestration/README.md)
the individual problems, [`api/`](../api/README.md) the routes. This page runs the other way —
straight through, one block at a time — so the sequence is visible before the parts are.

It is descriptive, not normative. Where a flow is not implemented yet, it says so and points at
the use case that owns it.

For the same story told as a deck of diagrams — one idea per picture, in the same order — see
[`lifestory/README.md`](lifestory/README.md). This page is the long version; that one is the
short version.

## Two layers, and two things called a branch

Before any of the flows: *branch* names two different things here, one in each layer, and every
sequence below depends on the difference.

| | **BNG branch** — a side chain | **CTAM branch** |
|---|---|---|
| What it is | a competing sequence of block headers | a sparse overlay of the context bits that differ from the trunk, plus an ordered calculation cursor |
| Where it lives | on disk, in the block index | in memory, keyed by `branch_key` |
| How it ends | in its own **block tip** | discarded, or folded into the trunk by a commit |
| Who resolves it | consensus, by accumulated work | nobody — a CTAM branch never picks a tip |

The BNG layer is a tree of blocks, each path through it ending in a tip. The CTAM layer is one
**trunk** — a dense `2^context_size` bit table parked on exactly one block of the active chain,
identified by the `bng_height` / `bng_block_hash` checkpoint — plus however many overlays are
alive at that moment.

The layers nest rather than mirror each other. One block in the BNG tree can unfold a whole tree
of CTAM branches to evaluate it: a verify branch, a mining branch and its clones, or a rewound
branch carrying a replay lineage. At most one of them is ever committed, and only after BNG has
already adopted that block — evaluating a side chain makes no CTAM branch canonical. The full
statement of the rule is
[`ctam-branches-vs-trunk.md` §12](../ctam-branches-vs-trunk.md#12-ctam-branches-are-not-blockchain-branches);
the picture is
[slide 1a](lifestory/README.md#1a--two-layers-and-two-different-things-called-a-branch).

From here on, *branch* means the CTAM sense unless the text says *side chain* or *block tip*.

## The one-sentence version

BNG decides; CTAM computes and remembers. Every interesting sequence is the same three moves in
some order: **get to the right state**, **calculate on a branch**, and — only if BNG has decided —
**commit**.

```text
                 ┌──────────────────────────────────────────────┐
                 │  get to the right state                      │
                 │    already there?         -> POST /branches  │
                 │    behind the trunk?      -> + /rewind       │
                 │    ahead of the trunk?    -> + replay        │
                 └───────────────────┬──────────────────────────┘
                                     v
                 ┌──────────────────────────────────────────────┐
                 │  calculate    POST /crypto/cta_sha256        │
                 │               (or POST /mining for a search) │
                 └───────────────────┬──────────────────────────┘
                                     v
                        has BNG adopted this block?
                          no  -> discard. Machine unchanged.
                          yes -> POST /branches/{key}/commit
```

Only the last arrow mutates anything shared. Everything above it is free to fail, race, or be
thrown away.

## Flow 1 — validating a header from a peer

The common case, and the one that must never move the trunk. Its parent is the current trunk tip.

```text
BNG                                CTAM
 |                                  |
 |-- GET /status ------------------>|   confirm context_size and that the
 |<------------------- {..} --------|   checkpoint is the header's parent
 |                                  |
 |-- POST /crypto/cta_sha256 ------>|   payload = serialized header work bytes
 |     keep_branch: false           |   context_size_difficulty = nMajorWorkCtxSize
 |     injection_rounds_difficulty  |   injection_rounds_difficulty = minor difficulty
 |<--------- {digest_hex} ----------|   work branch created and discarded
 |                                  |
 compare digest_hex against the header's claimed CTA hash, and against the
 energy target. Accept or reject. Nothing to undo either way.
```

`context_size_difficulty` is required and must equal the live `context_size`. A `422` here is
always a client wiring fault — CTAM refuses rather than resizing itself, deliberately, so that a
peer on the wrong retarget schedule fails loudly instead of quietly moving consensus-critical
memory. If the header's `nMajorWorkCtxSize` differs from the live size, resize *first*
(see Flow 5).

**Today:** implemented by `CtamMiningBackend::VerifyHeader()`.

## Flow 2 — validating a header whose parent is not the trunk tip

Same shape, one prefix. This is where the trunk being in the wrong place stops being fatal.

```text
 |-- GET /status ------------------>|   labelled tip and rewind_usable_depth
 |-- POST /branches --------------->|   -> R  (empty)
 |-- POST /branches/R/rewind ------>|   tip_* = what BNG believes is live
 |     back_to_* = the parent       |   assert BNG-derived checkpoint sizes
 |<--- {overlay_entries, ...} ------|   trunk untouched; journal not consumed
 |                                  |
 |-- POST /crypto/cta_sha256 ------>|   clone_from: R, keep_branch: false
 |<--------- {digest_hex} ----------|
 |                                  |
 DELETE /branches/R
```

If the parent is on a **side chain** rather than simply behind, rewind to the last common
ancestor and then replay the competing headers forward on `R` with `keep_branch: true`, oldest
first, chaining each call's `branch_key` into the next `clone_from`. Still nothing committed —
BNG has not chosen yet.

**Today:** implemented. `CtamMiningBackend::VerifyHeaderOnce()`
([`ctam_miner.cpp:423`](../../../src/node/ctam_miner.cpp)) runs exactly this: it rewinds a
disposable branch to a parent behind the trunk, or to `LastCommonAncestor()` for a side chain,
then replays the competing lineage forward on that same branch. Nothing commits.
See [OUC-001](../orchestration/OUC-001-branch-rewinding/README.md).

## Flow 3 — mining, and adopting the winner

The one flow that is *supposed* to move the trunk forward.

```text
 |-- POST /mining ----------------->|   nonce range, difficulty triple,
 |<------------- {job_id} ----------|   keep_branch: true
 |                                  |
 |-- GET /mining/{job_id} --------->|   poll; the worker holds only a read lock
 |<-- {status: running, attempts} --|   per 1024-nonce chunk, so this stays responsive
 |          ... repeat ...          |
 |<-- {found: true, branch_key: W, winning_nonce, digest_hex}
 |                                  |
 independently replay the solved header to verify it (Flow 1)
 |                                  |
 |-- POST /branches/W/commit ------>|   bng_height + bng_block_hash, together
 |<------ {status: committed} ------|   trunk advances; ALL branches cleared;
 |                                  |   one rewind operand pushed
```

Three things that bite here:

- **Always send both checkpoint fields.** A commit without them clears the entire rewind
  journal — the trunk moved with no undo record. It is not merely "a commit that skipped
  metadata"; it costs the node its recovery runway.
- **Only a winner may be retained.** Failed, stopped, and exhausted searches keep no branch.
- **The commit is a global event.** Every other branch in the machine dies with it, including
  any validation work in flight on another code path. That is correct, not a limitation — an
  orphaned overlay has no surviving base to interpret it against. See
  [OUC-004](../orchestration/OUC-004-trunk-commit-impact/README.md).

**Today:** implemented by `CtamMiningBackend::SolveHeader()`.

## Flow 4 — connecting and disconnecting

```text
connect an adopted block                disconnect the tip
------------------------                -------------------
trunk is at the block's parent          POST /branches            -> R
POST /crypto/cta_sha256                 POST /branches/R/rewind   (num_of_commits: 1)
   keep_branch: true       -> B         POST /branches/R/commit   (untouched = pure pop)
POST /branches/B/commit                    pure pop; trunk moves BACK one block;
   bng_height, bng_block_hash              one operand popped
```

Commit exactly one checkpointed branch per adopted block, so that one disconnect corresponds to
one rewind operand. At height 1 there is nothing to pop: the height-zero boundary is
`POST /admin/reset`, not a rewind.

A **reorg** may compose these two by pure-popping to the common ancestor and connecting the
selected chain oldest-first. CTAM 0.5.0 also permits a mutated rewind branch to commit a
replacement tip atomically. BNG chooses first and must preserve the per-block checkpoint
granularity it needs for later disconnects; CTAM never decides a tip.

**Today:** implemented on the branch API. `RewindDisconnectedBlock()` does the single-block pure
pop, and `CommitReorgPivot()` ([`ctam_sync.cpp:317`](../../../src/node/ctam_sync.cpp)) takes the
replacement-tip shape — rewind to the fork, hash the first adopted block onto that branch, commit
*it* with the adopted height/hash. See [`integration.md`](../integration.md).

## Flow 5 — the two things that invalidate everything

Both are machine-wide, both take the write lock, and neither can be prevented by a caller
mid-sequence.

| | Trunk commit | Context resize |
|---|---|---|
| Trigger | any adopted block, anywhere in the node | a GIP-0003 epoch boundary moving `nMajorWorkCtxSize` |
| Branches | cleared — the next call against one fails | survive with their own logical size and effective view |
| How a caller notices | missing/orphan error | branch DTO size; wrong branch difficulty is `422` |
| Rewind journal | one operand pushed (or the stack cleared, if metadata was omitted) | preserved as mixed-size history; pending transition enters the next checkpointed commit |

The two operations remain different: commit invalidates a generation, while resize prepares a
new logical view without rewriting existing branches. See
[OUC-005](../orchestration/OUC-005-context-resize-and-stale-work/README.md).

The required sequence at an epoch boundary is: read the header's `nMajorWorkCtxSize`, compare
against `GET /status`, `POST /admin/context-size` if they differ, *then* hash. And when replaying
across several epochs, apply each epoch's size **in order** — growth is path-independent but
shrink is not, so jumping to the tip's size diverges.

## Flow 6 — starting up

The only flow where the direction is diagnosed rather than chosen, because BNG's chainstate and
CTAM's `--state-path` are two stores with no shared transaction.

```text
GET /status  ->  CTAM's bng_height / bng_block_hash
     |
     +-- equals BNG's active tip ------------> done
     |
     +-- CTAM behind (M < N) ----------------> replay M+1..N, commit each  (Flow 4)
     |
     +-- CTAM ahead (committed N+1, BNG
     |   flushed only N) --------------------> rewind + pop-commit         (Flow 4)
     |
     +-- neither (diverged) -----------------> LastCommonAncestor, rewind to it,
     |                                         then replay forward
     |
     +-- gap exceeds the runway, or the
         common ancestor is genesis ---------> POST /admin/reset + full replay
```

*Ahead* is the common direction, not the rare one: mining commits the CTAM winner before BNG
finishes body validation and flush, so at runtime CTAM is routinely ahead of BNG's durable tip and
a crash lands in that window by default. That was considered and deliberately not fixed — an
oversized ahead-gap simply falls through to reset + replay, which is slower but loses nothing,
because BNG is the source of truth and headers replay losslessly from the block index.

**Today:** implemented by `EnsureCtamAlignedTo()`, called from `init.cpp` after the block index
loads and before mining or inbound blocks are accepted. See
[OUC-003](../orchestration/OUC-003-restart-reconciliation/README.md).

## What to do when a call fails

Client-side reading of the daemon's status codes. The full server-side taxonomy is in
[`api/02-auth-errors.md`](../api/02-auth-errors.md).

| Symptom | What it means | Move |
|---|---|---|
| `422` context size mismatch | the header's `nMajorWorkCtxSize` ≠ live `context_size` | resize first (Flow 5); never relax the check |
| `409` on commit, "orphaned" | a commit landed underneath; the branch's base is gone | re-fork from the new trunk and redo the work |
| `409` on commit, missing branch | same, one step later — note this is **409, not 404** | as above |
| `409` on rewind, tip mismatch | the caller's `tip_*` is stale | re-read `/status`, recompute `k`, retry |
| `409 rewind-history-mismatch` | tip/target identity or context-size assertion disagrees with retained history | recompute from BNG ancestry; reset + replay if CTAM history is not the selected lineage |
| `409 reorg-metadata-required` | a dirty rewind branch was committed without replacement identity | supply the adopted tip or rebuild a pure-pop flow |
| `409 mining-job-running` on rewind-aware commit or resize | a mining job is running | stop the job, wait for terminal state, then retry |
| `404` on rewind | the jump exceeds `rewind_usable_depth` | reset + replay (Flow 6) |
| `state_in_sync: false` on `/status` | a commit applied but did not persist | `POST /admin/state/save` to surface the I/O error; the commit itself stands |
| ambiguous transport failure on a `POST` | the request may already have executed | **never blindly retry.** Read `/status` and reconcile — only idempotent `GET`s are safely retried |

## See also

- [`README.md`](../README.md) — the contract these flows must obey
- [`state-algebra.md`](../state-algebra.md) — why rewind and commit are sound, and what they cost
- [`orchestration/README.md`](../orchestration/README.md) — the per-situation catalogue, with open questions
- [`integration.md`](../integration.md) — which of these flows the C++ client actually performs today
