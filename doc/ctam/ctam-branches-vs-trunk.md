# CTAM branch and trunk architecture

This page expands the state model introduced in [`README.md`](README.md). It describes the
expected CTAM branch/trunk architecture and its caller-visible consequences for CTAM 0.7.0.
Current BNG/Core wiring, implementation gaps, and status belong in
[`integration.md`](integration.md).

The central model is:

> A CTAM branch is a small, private L1 lookup overlay. The CTAM trunk is the large, committed L2
> backing table shared by every branch. Effective state is the branch and trunk read together.

This is why a branch is cheap, why branch calculations do not mutate shared state, why many
candidate branches can coexist, and why a branch becomes invalid when its parent trunk generation
changes.

## 1. One effective state, two lookup layers

The trunk and a branch are not two independent copies of the same context. They form one
two-level lookup:

| Layer | Ownership | Representation | Lookup behavior |
|---|---|---|---|
| **L1: CTAM branch** | Private to one branch | Sparse map containing only differences from trunk | Read first; a present entry overrides trunk. |
| **L2: CTAM trunk** | Shared by all branches | Dense committed table of `2^context_size` bits | Read only when L1 has no entry. |

For a branch `B` and context index `i`:

```text
effective_bit(B, i) =
    B.states[i]       if B contains an override for i
    trunk.states[i]   otherwise
```

The L1/L2 terminology describes lookup precedence and sharing, like a small private cache over a
large common backing table. It does not claim hardware-cache behavior or a measured latency
relationship.

```text
                         shared committed trunk T (L2)
                         /             |             \
                branch A (L1)    branch B (L1)    branch C (L1)
                sparse diffs     sparse diffs     sparse diffs
```

A calculation through branch A observes A's overrides and the shared trunk. It never observes
the private overrides in branch B or C. The three branches therefore have isolated effective
states without allocating three more dense trunk-sized tables.

## 2. A branch stores differences, not a snapshot

The trunk owns the complete committed bit table. A new branch starts with an empty `states` map,
so every lookup initially falls through to trunk.

When branch work changes an effective bit:

```text
if new_value == trunk.states[index]:
    remove branch.states[index]
else:
    branch.states[index] = new_value
```

This rule has two important consequences:

- Branch storage grows with the number of bits that differ from trunk, not with
  `2^context_size`.
- An absent branch entry means “use the shared trunk value,” not “the value is false” or “state is
  unknown.”

The branch is therefore an overlay, not a copied snapshot and not a second canonical state.
During branch calculation the trunk remains read-only.

## 3. State carried by each layer

The logical CTAM trunk includes:

| Trunk state | Purpose |
|---|---|
| Dense context bit table | Shared L2 fallback for every branch lookup. |
| `context_size` | Selects the table size and context-index mask. |
| `prev_ctx_seed` | Shared seed used when a branch has not yet established its own continuation. |
| `trunk_hash` | Chained 32-byte generation identity used to bind branches to the backing state they overlay. Non-repeating since CTAM 0.7.0, so equality with a branch's `parent_trunk_hash` is a sound check on its own. |
| BNG height/hash checkpoint | Identifies the BNG active-chain prefix represented by committed state. |

Each CTAM branch includes:

| Branch state | Purpose |
|---|---|
| `key` | Identity returned to callers and used for clone, CXOR, and commit operations. |
| `name` | Optional caller label. |
| `parent` / `parent_trunk_hash` | Trunk generation against which the sparse differences are defined; the `trunk_hash` that was live when the branch was created. |
| `states` | Sparse L1 overrides relative to that trunk generation. |
| `cxor_count` | Number of ordered CXOR calls accumulated on this branch cursor. |
| `last_ctx_seed` | Branch-local continuation seed after its latest CXOR call. |
| `context_size` | Branch-local logical address-space exponent; may differ from the live trunk after rewind or resize. |
| rewind provenance | Present only on a branch produced by `POST /branches/{key}/rewind`; records the journal segment folded into the overlay and selects rewind-aware commit. |

The REST branch-info DTO exposes identity, parent, explicit orphan state, CXOR count,
`overlay_entries`, `last_ctx_seed`, `context_size`, and rewind provenance. The sparse map itself
is not returned.

## 4. The seed also follows L1-then-L2 fallback

The two-layer model applies to more than context bits. It also determines how an ordered CXOR
sequence starts and continues:

```text
seed_for_next_cxor =
    branch.last_ctx_seed   if this branch has already run CXOR
    trunk.prev_ctx_seed    otherwise
```

The first CXOR call on a branch inherits the shared trunk seed. That call records its final
sliding-window value in `branch.last_ctx_seed`. Every later CXOR call on the same branch continues
from the branch-local seed instead of restarting from trunk.

The branch is consequently both:

- a sparse L1 lookup overlay; and
- an ordered cursor carrying the state needed for the next calculation.

Repeated calculations on one branch are causally ordered. Reordering them, replaying each one on
a fresh branch, or silently switching to another branch changes the effective input state and can
change the resulting digest.

## 5. CXOR changes only the branch overlay

For each input bit, CXOR conceptually performs:

1. Derive a context index from the sliding window.
2. Read the effective context bit through branch-first, trunk-fallback lookup.
3. XOR the effective context bit with the input bit to produce the output bit.
4. When state changes, update the branch overlay relative to trunk.
5. Advance the sliding window.

After the input is processed, CTAM stores the final window in `last_ctx_seed` and increments
`cxor_count`. None of those actions mutate trunk.

This supports an ordered sequence of calculations without moving shared committed state:

```text
trunk T
  |
  +-- branch B: calculate step 1
                 calculate step 2 using B's overlay and seed
                 calculate step 3 using B's updated overlay and seed
                 discard B

trunk remains T throughout
```

## 6. Cloning creates another L1 overlay over the same L2 trunk

Cloning a CTAM branch copies its sparse overrides, `cxor_count`, `last_ctx_seed`, and optional
name. The clone retains the same trunk-generation parent as its source.

The result is not a nested lookup chain such as clone → source branch → trunk. It is a new,
independent L1 overlay that contains the source branch's effective differences at clone time and
falls directly back to the same shared trunk:

```text
                       trunk T
                       /     \
            source branch S   clone C
            copied cursor      copied cursor
```

After cloning, work on S cannot affect C, and work on C cannot affect S. This is the mechanism for
forking an in-progress calculation into isolated candidate continuations.

## 7. Branch lifecycle and API operations

| Operation | Branch effect | Trunk effect |
|---|---|---|
| `POST /branches` | Create an empty L1 overlay with `parent = trunk_hash` and the live logical size. | None. |
| `POST /branches/{key}/clone` | Copy one branch's overlay, cursor, and rewind provenance into an independent sibling. | None. |
| `POST /branches/{key}/cxor` | Mutate that branch's overlay, seed, and CXOR count. | None. |
| `POST /branches/{key}/rewind` | Fill an **empty** branch's overlay with a historical diff and set its seed to the target checkpoint's. Other branches untouched; journal not consumed. | None. |
| `POST /crypto/cta_sha256`, `keep_branch=false` | Create or clone a work branch, calculate, then discard the new work branch. | None. |
| `POST /crypto/cta_sha256`, `keep_branch=true` | Create or clone a work branch, calculate, and retain it under the returned `branch_key`. | None. |
| `GET /branches` | Inspect retained branch identity, lifecycle, logical-size, overlay, seed, and rewind metadata. | None. |
| `DELETE /branches/{key}` / `DELETE /branches` | Release one or all live work branches. | None; journal unchanged. |
| `POST /branches/{key}/commit` | Consume a retained branch and clear the branch registry. | Fold branch work into trunk and advance its generation. |
| `POST /branches/{key}/commit` on an **untouched rewound** branch | Same. | Pop K journal operands and restore the historical checkpoint. |
| `POST /branches/{key}/commit` on a **mutated rewound** branch | Same; replacement checkpoint metadata required. | Replace the old suffix and append a rewindable replacement operand. |

Branch rewind is the one operation that both writes an overlay and touches nothing else. It is
therefore safe to run against a live, busy daemon — including while a mining job is searching. The
trunk moves only at commit, which is where the mining interlock lives.

`POST /crypto/cta_sha256` always performs its calculation on a newly created work branch: either
an empty branch from trunk or a clone selected by `clone_from`. For an ordered crypto sequence,
the caller retains a result and supplies its `branch_key` as the next call's `clone_from`.

Retained branches are ephemeral in the architectural contract. CTAM 0.5.0 does serialize them as
part of a checkpoint, but callers must not treat uncommitted branch work as canonical or durable.
Commit, reset, or state load clears the registry; explicit DELETE endpoints release abandoned
branches sooner.

## 8. Commit folds L1 into L2

Commit is the only operation that promotes calculated work into shared trunk state — in either
direction. Administrative reset, resize, and state load are separate recovery and lifecycle
operations.

Before commit, CTAM requires:

```text
branch.parent == current trunk_hash
```

On successful checkpointed commit, the externally relevant transition is:

1. Apply the sparse branch differences to the dense trunk table.
2. Promote `branch.last_ctx_seed` to `trunk.prev_ctx_seed` when present.
3. Chain a new `trunk_hash` from the previous one and a digest of the committed delta.
4. Store the supplied BNG height/hash checkpoint.
5. Retain one bounded rewind operand for the committed block.
6. Clear all retained CTAM branches, including siblings.
7. Attempt to persist the new checkpoint.

Because every stored branch entry denotes a bit that differs from trunk, CTAM can fold the branch
into trunk by toggling those indexed trunk bits. The resulting L2 table is the effective context
that the committed branch represented immediately before commit.

After commit, future branches fall back to this new shared table and inherit its promoted seed.

Toggling — rather than assigning — is why the operation runs equally well backwards. A committed
branch is retained in a bounded journal and is, by that same algebra, its own undo record. The
backward direction is [`POST /branches/{key}/rewind`](api/04-branches.md#post-brancheskeyrewind)
followed by a commit; see [`state-algebra.md`](state-algebra.md).

## 9. Why a trunk change invalidates sibling branches

Suppose A and B are both derived from trunk generation T:

```text
trunk T
  +-- branch A: differences relative to T
  +-- branch B: differences relative to T
```

If A commits, trunk changes from T to generation A. B's sparse entries are still differences
relative to T, not differences relative to the new trunk A. Reading B as an overlay over A would
combine two incompatible generations and would not reconstruct the state B originally represented.

Therefore:

- a branch whose `parent_trunk_hash` differs from `trunk_hash` is orphaned;
- an orphan cannot commit;
- callers must treat an orphan as dead rather than continue calculating on it; and
- relevant work must be re-forked and replayed from a valid base.

CTAM 0.5.0 clears the retained branch registry during commit, so sibling branches are normally
dropped immediately. The parent-generation rule is still the architectural invariant that makes
the transition correct.

## 10. Linear trunk, chained branches

The model has two separate causal orders.

### Across trunk generations: linear

Only one branch can advance a given trunk generation:

```text
T --commit A--> A --commit D--> D
 \
  +-- sibling B loses eligibility once A commits
```

Concurrent candidates race. At most one can be adopted from generation T; later candidates must
be derived from the new generation.

### Within a branch: chained

One branch can carry many ordered transformations:

```text
B0 --step 1--> B1 --step 2--> B2 --step 3--> B3
```

The sparse overlay, `last_ctx_seed`, and `cxor_count` carry forward. “Keep” therefore means
**keep the cursor so it can be extended**, not make the branch canonical.

## 11. Transactional state transitions

*Transactional* describes caller discipline, not a daemon transaction mechanism. CTAM has no
transaction object, isolation level, or abort endpoint.

| Transition | Branch ending | Trunk ending |
|---|---|---|
| **Verify and forget** | Work branch discarded; logical rollback. | Unchanged. |
| **Verify and keep** | Branch retained temporarily for ordered continuation or cloning. | Unchanged. |
| **Verify and commit** | Branch consumed and its registry cleared. | Mutated to the branch's effective state. |

Anything not committed may be lost. Dropping uncommitted work is the rollback behavior.

## 12. CTAM branches are not blockchain branches

Use qualified language:

- **CTAM branch**: an L1 state overlay and ordered calculation cursor;
- **CTAM trunk**: the shared committed L2 context state;
- **BNG side chain** or **blockchain branch**: a competing sequence of block headers;
- **BNG active chain**: the blockchain selected by BNG/Core.

A BNG side chain can require one or more CTAM branch lineages for evaluation. Checking a
blockchain branch does not make any CTAM branch canonical and does not authorize a trunk commit.

The expected discipline is:

| BNG activity | CTAM behavior |
|---|---|
| Validate one candidate header | Calculate on a CTAM branch and discard it. |
| Validate an ordered header sequence | Carry a CTAM branch lineage oldest-first, then discard it. |
| Compare competing BNG side chains | Use isolated CTAM branch lineages from the same valid base; commit none during evaluation. |
| Mine a winning next block | Retain the winner and commit only after re-checking its trunk parent. |
| Connect an adopted active-tip block | Replay it from its active parent and commit one checkpointed branch. |
| Validate against a state the trunk has moved past | Rewind a fresh branch to that checkpoint, calculate on it, discard it. Nothing else in the machine changes. |
| Adopt a reorganization | Let BNG choose first; then either pure-pop to the common ancestor and replay, or commit a mutated rewind branch as a replacement tip. Preserve the checkpoint granularity needed for later one-block disconnects. |

Evaluation is branch work. Trunk movement happens only when BNG adopts state.

## Quick reference

| Property | CTAM trunk | CTAM branch |
|---|---|---|
| Lookup layer | Shared L2 fallback | Private L1 override |
| Storage | Dense retained backing plus a live logical size | Sparse map of differences plus a branch logical size |
| Visibility | Shared by every valid branch | Visible only through that branch |
| Seed | Shared `prev_ctx_seed` | Local `last_ctx_seed`, then trunk fallback |
| Mutation during CXOR | None | Overlay, seed, and count change |
| Generation relationship | Identified by `trunk_hash` | Bound to `parent_trunk_hash` |
| Multiplicity | Exactly one | Many can coexist |
| Clone behavior | Not cloneable | Copies overlay and cursor into an independent sibling |
| Normal promotion | Receives one committed branch | Explicit commit only |
| Lifetime | Canonical until commit/recovery changes it | Ephemeral until discarded or committed |
| BNG identity | Carries committed height/hash checkpoint | Rewind provenance can identify a historical base; replacement identity is supplied only at commit |

## Related documentation

- [`README.md`](README.md) — client contract and expected BNG/CTAM behavior
- [`api/04-branches.md`](api/04-branches.md) — branch lifecycle endpoints
- [`api/05-branch-operations.md`](api/05-branch-operations.md) — CXOR and commit requests
- [`api/06-crypto.md`](api/06-crypto.md) — CTA-SHA256 branch creation, cloning, and retention
- [`integration.md`](integration.md) — current BNG/Core wiring and implementation gaps
