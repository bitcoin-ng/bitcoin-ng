# CTAM client architecture and REST contract

This is the client-facing entry point for the CTAM server used by BNG. It describes the REST
contract and the state transitions a caller builds from REST calls. It describes the state model
where that model affects callers, without documenting the Rust service implementation itself.

**Documented server version: CTAM 0.7.2.** The route paths are currently unversioned. The
detailed API reference in [`api/`](api/README.md) is copied from the CTAM 0.7.2 source
tree; see [`api/SYNC.md`](api/SYNC.md) for how that snapshot is refreshed.

Statements below that name an older release (0.4.0, 0.5.0) are dating the change, not the
current CTAM server — they say when a capability arrived and still hold. Since 0.5.0 five things
moved: proof-of-work digests are compared little-endian (`0.5.1`, coupled with the BNG verifier
fix), `rewind_history_depth` defaults to 288 rather than 16 (`0.6.0`), the trunk gained a real
identity (`0.7.0`), the network gained one separate from it (`0.7.1`), and `S0` became a rewind
target (`0.7.2`).

> **0.7.0 — `trunk_key` became `trunk_hash` (CTAM-0008).** The old `u64` was inferred on load, meant
> "could not determine" when zero, and reused values because branch keys restart. It is replaced by
> a chained 32-byte hash, rendered on the wire as 64-char lowercase hex, that moves on **every**
> commit — checkpointed or not — and never repeats. `GET /status` also gained `seed_empty_trunk`.
>
> Two consequences worth carrying into any BNG-side reading of this page:
>
> - **The initial state is computable by BNG**, from the context size,
>   `resize_seed_blob_sha256` and `seed_empty_trunk`. Comparing `trunk_hash` against it is an exact
>   "nothing committed since reset" test, so no `is_initial_state` flag exists or should be added.
>   The encoding is a cross-repo contract: [`api/08-data-models.md`](api/08-data-models.md#trunk-identity-the-cross-repo-encoding).
> - **The sequence of `trunk_hash` values a CTAM server reports is the sequence of trunk mutations
>   it performed.** That is what makes "which trunk state was this CTA-SHA256 digest computed
>   against?" an answerable question, and it is why it is worth the release. See
>   [`state-algebra.md` §6](state-algebra.md).
>
> This was a **coupled** release on both the wire and on disk: `STATE_FORMAT_VERSION` 5 → 6 with
> pre-v6 refused outright and no migration. Upgrading means stop the CTAM server, discard the state
> directory, replay.

> **0.7.1 — `network_s0_hash`, the identity `trunk_hash` could never be.** 0.7.0 evaluated S0 at the
> *live* `context_size`, so its value moved whenever the memory dial retargeted. That is fine for
> naming a trunk generation and disqualifying for naming a network. 0.7.1 keeps the preimage, the
> tag and the fixed vectors, and pins the context size at the **floor** for a second value published
> as `network_s0_hash` on `GET /status`.
>
> - **`network_s0_hash` answers "which network?"** — four per-network constants, invariant across
>   resize, commit, reset and restart. BNG derives it from `chainparams` before connecting and
>   refuses to start against a server reporting a different one.
> - **`trunk_hash` answers "where in it?"** — reset origin, then one link per commit.
> - **The pair answers "is the trunk at `S0`?"** without recomputing anything:
>   `trunk_hash == network_s0_hash` reads straight off one response. BNG resets at context size 27,
>   so the reset origin *is* `network_s0_hash`. It is a statement about state, never about history —
>   a reset reproduces the value, and so does a rewind back to `S0`.
>
> Not coupled: no format bump, and the only wire change is an added field.

> **0.7.2 — `S0` is a rewind target.** The first commit after a reset used to be a one-way door:
> its journal entry names no parent block, because its parent is a *state*, and both the runway walk
> and the pop-mode commit read that absence as "nothing to rewind to". Nothing about the state made
> the jump impossible — commit is a GF(2) flip, so the operand is a complete undo record — only the
> way to name the target was missing.
>
> - **Null names it.** `POST /branches/{key}/rewind` with `back_to_height: null` *and*
>   `back_to_block_hash: null` targets `S0`; one without the other is `422`, and a fabricated
>   height-0 checkpoint is still `409`. Committing the untouched branch is an ordinary pure pop.
> - **The result is `S0`, not something like it** — same trunk bits, same context seed, the recorded
>   reset `trunk_hash` back, `bng_height`/`bng_block_hash` null, journal consumed. It is not a
>   reset: a reset *discards* the journal, this *consumes* it.
> - **`/status` gains `rewind_can_reach_s0`**, because `rewind_oldest_height` is null both for an
>   empty runway and for an `S0` floor, and `rewind_usable_depth` is one larger wherever the
>   genesis-side operand is retained.
>
> For BNG this is the release that makes genesis an ordinary block in both directions: it is mined,
> CTA-hashed and committed like any other, and now its commit can be undone. See
> [`../gip/GIP-0003-dual-mining-difficulty/spec/08-genesis-and-height-zero.md`](../gip/archived/GIP-0003-dual-mining-difficulty/spec/08-genesis-and-height-zero.md).
> Not coupled: no format bump, and the only wire changes are an added field and a widened type.

## Read this page first

The contract can be reduced to five rules:

1. The **CTAM trunk** is the one committed backing state. It is carried across calls and shared
   by every CTAM branch.
2. A **CTAM branch** is a small, sparse first-level lookup table over that shared trunk. A state
   read checks the branch first; on a miss it falls back to the trunk's second-level table.
3. Branch work changes only the first-level overlay and its branch-local cursor. Until committed,
   it is ephemeral and must not be treated as canonical or durable.
4. `POST /branches/{key}/commit` is the only normal data-path call that folds branch work into
   the trunk. A successful commit consumes the branch generation and advances the trunk.
5. Commits are linear. Extending work within a CTAM branch is chained. Neither order can be
   rearranged safely.

The word *transactional* in this documentation is an analogy to the caller discipline: work is
prepared out of sight on a branch, an explicit commit makes it canonical, and uncommitted work is
discarded. CTAM has no transaction object, isolation levels, or abort call. The actual interface
has CTAM branches and one branch-commit operation.

Administrative reset, resize, and state-load calls are control-plane recovery operations. They can
replace or transform live machine state, but they are not an alternative way to promote computed
branch work in the normal mining and validation path.

Rewind is **not** one of them. Since CTAM 0.4.0 it is a branch operation: it materialises an
earlier checkpoint on an empty branch, changing nothing, and the trunk moves only if that branch
is then committed — through the same rule 4 as any other commit. Going backwards and going
forwards use one mechanism. CTAM 0.5.0 extends the same mechanism across context-size changes and
allows a rewound-and-then-mutated branch to replace the old suffix with a new reorg tip.

## Terminology

CTAM branches and blockchain branches are different objects. Use the qualified terms in code and
design discussions:

| Term | Meaning |
|---|---|
| **CTAM trunk** | The shared, committed backing lookup table plus its seed and current BNG height/hash checkpoint. |
| **CTAM branch** | A sparse, branch-private lookup overlay over one CTAM trunk generation, plus its own continuation seed and counters. |
| **BNG active chain** | The blockchain selected by BNG/Core as active. |
| **BNG side chain** or **blockchain branch** | A competing sequence of blocks in the block index. |
| **commit** | Fold one CTAM branch into the CTAM trunk; not a block-index or database commit. |

A BNG side chain is evaluated using one or more CTAM branches. It does not become the CTAM trunk
merely because its headers were checked.

## A tree of state trees

The main BNG/CTAM mental model is a **tree of trees**. BNG owns the outer tree: the block index
contains the active chain and competing candidate block branches. Every block tip in that tree
denotes a corresponding post-block CTAM effective state. That state may be live in the daemon,
temporarily represented by a CTAM branch, or reconstructible by rewinding and replaying from a
known ancestor; BNG remains the source of truth for which block and ancestry it belongs to.

At any moment, one node of the outer block tree is materialized as the root of an inner CTAM
state tree:

- the **CTAM trunk** is the committed state at that BNG block tip, identified by its BNG height
  and block hash; and
- **CTAM branches** are isolated candidate continuations over that trunk state, used to validate
  a candidate, carry an ordered fast-forward run, or mine the next block.

For example, while CTAM is anchored at BNG block `B`, candidate block sequences can be evaluated
as separate CTAM lineages:

```text
BNG block tree (outer)                 CTAM state tree rooted at B

G --- A --- B --- C                    trunk T(B)
           |                              +-- branch for C
           +--- D --- E                   +-- branch lineage for D -> E
                                          +-- branch used to mine B's successor
```

The inner tree is a dynamic working view, not a permanently stored CTAM subtree under every BNG
block. If BNG adopts `C`, its winning CTAM branch is committed and `T(C)` becomes the new trunk;
the old sibling branches are discarded or orphaned. If BNG instead reorganizes from `C` to
`D -> E`, orchestration first moves the CTAM trunk back to the common state `T(B)` — by rewinding
a branch to that checkpoint and committing it — then fast-forwards by replaying and committing `D`
and `E` oldest-first. Thus BNG chooses a route through the outer
block tree, while CTAM materializes, branches from, rewinds, and advances the state associated
with that route.

## Two layers of the interface

The interface has two layers that must not be conflated.

### Calls

Each HTTP request is one indivisible daemon operation from the caller's perspective. The BNG
client surface consists of these 20 route forms:

| Call | Purpose in the C++ client |
|---|---|
| `GET /health` | Liveness check. |
| `GET /status` | Read live context size, trunk generation, BNG checkpoint, branch count, and the live rewind runway. |
| `POST /crypto/cta_sha256` | Hash on a fresh or cloned CTAM branch; discard or retain it. Carries the paired tip precondition. |
| `POST /branches` | Create an empty branch — the base a rewind is materialised onto, or a verification lineage's root. |
| `GET /branches` | List live branches. |
| `GET /branches/{key}` | Read one branch's context size, overlay size, and orphan state — how a retained verification lineage is revalidated. |
| `POST /branches/{key}/clone` | Fork an existing branch. |
| `POST /branches/{key}/rewind` | Materialise an earlier BNG ancestor's state on that branch, without touching the trunk. |
| `POST /branches/{key}/commit` | Fold retained work into the trunk and attach BNG checkpoint metadata; a rewind-aware commit either moves back or atomically replaces a suffix. |
| `DELETE /branches/{key}` | Release abandoned branch work without changing trunk or history. |
| `DELETE /branches` | Release all live branch work without changing trunk or history. |
| `POST /admin/reset` | Return to the zero-block state before replay. |
| `POST /admin/context-size` | Reconcile the live context size with a header's major difficulty. |
| `GET /admin/state` | Inspect the persisted checkpoint without loading it. |
| `POST /admin/state/save` | Force a durable checkpoint and surface I/O errors the commit path only records. |
| `POST /admin/state/load` | Load a persisted checkpoint. |
| `POST /mining` | Start an asynchronous nonce-search job. |
| `GET /mining/{job_id}` | Poll a mining job. |
| `POST /mining/{job_id}/stop` | Request cooperative cancellation. |
| `POST /crypto/mine_csha256` | Synchronous compatibility mining call. |

The complete daemon API additionally exposes `POST /branches/{key}/cxor` and `GET /mining`, which
the C++ client does not call. The complete route and DTO reference is in
[`api/`](api/README.md); the implementation mapping of these surfaces belongs in
[`integration.md`](integration.md).

> **Retired in 0.4.0.** `POST /admin/trunk/rewind` no longer exists. Undoing committed blocks is
> `POST /branches` → `POST /branches/{key}/rewind` → `POST /branches/{key}/commit`, where the last
> step automatically takes rewind-aware mode from the branch's provenance. That is exactly what
> `CtamRestClient::Rewind()` does.

A sequence of successful calls is not automatically a single atomic operation. Callers must
inspect every response, preserve ordering, and reconcile after an ambiguous failure. In
particular, the C++ transport retries a failed reused connection only for idempotent `GET`
requests; it does not blindly repeat `POST` because the first request may already have executed.

### State transitions

A state transition is the higher-level operation a caller composes from one or more calls. Name
them by how the working branch ends:

| State transition | Calls | CTAM branch ends as | CTAM trunk |
|---|---|---|---|
| **verify and forget** | `POST /crypto/cta_sha256`, `keep_branch=false` | Discarded (logical rollback). | Unchanged. |
| **verify and keep** | `POST /crypto/cta_sha256`, `keep_branch=true` | Retained under `branch_key`; extendable but still ephemeral. | Unchanged. |
| **verify and commit** | Verify and keep, then `POST /branches/{key}/commit` | Consumed and folded into trunk. | **Mutated.** |
| **rewind and commit** | `POST /branches`, `POST /branches/{key}/rewind`, then commit | Consumed; K journal operands popped. | **Moved back** to the target checkpoint. |

The fourth is the backward direction and shares the third's shape deliberately: nothing reaches
the trunk except through a commit. A rewind on its own is a **read**, safe to perform at any time
against a live daemon, and is the transition to reach for when a header must be checked against
state the trunk has already moved past.

Header pre-validation and BNG fork/reorg evaluation should end by forgetting. A multi-header
evaluation keeps a CTAM branch only long enough to extend its ordered lineage, then discards it.
Only a winning mining result or adoption of a block as the BNG active tip is entitled to move the
trunk forward.

## Stateful model

The same hashing request is not a pure function of its JSON fields. Its result also depends on
the trunk generation, the selected CTAM branch lineage, the accumulated CXOR state, and the
sliding-window seed at the time the daemon serves it.

### The effective state is a two-layer lookup

A CTAM branch is not a copy or snapshot of the trunk. It is a small lookup table containing only
the branch's differences from a much larger, shared trunk lookup table. The effective context
seen by CXOR is the two tables composed in lookup order:

| Lookup layer | Scope and representation | Read behavior | Write behavior during branch work |
|---|---|---|---|
| **L1: CTAM branch overlay** | Private to one branch; sparse `states` map. | Checked first. A present entry overrides the trunk bit. | Store a bit only while it differs from the trunk; remove the entry when it becomes equal again. |
| **L2: CTAM trunk backing table** | Shared by every branch; committed dense table of `2^context_size` bits. | Used as the fallback whenever L1 has no entry. | Read-only while a branch is being calculated; changed when branch work is committed or by administrative recovery. |

In compact form:

```text
effective_bit(branch, index) =
    branch.states[index]     if the L1 overlay contains index
    trunk.states[index]      otherwise                 # shared L2 fallback
```

The L1/L2 language describes lookup precedence and sharing, like a small per-branch cache over a
large common backing table. It is not a claim about CPU cache hardware or measured access latency.

Every non-orphan CTAM branch derived from generation T reads the same shared trunk but owns a
different sparse overlay:

```text
                       shared committed L2 trunk T
                       /            |            \
              L1 branch A     L1 branch B     L1 branch C
              sparse diffs    sparse diffs    sparse diffs
```

A read through branch A can see A's overrides and the shared trunk, but never B's or C's
overrides. This gives each branch an isolated effective state without allocating another dense
`2^context_size` table. Branch storage therefore grows with its differences, not with the size of
the trunk.

The sliding-window seed uses the same layered rule. On a branch's first CXOR call, it falls back
to the shared `trunk.prev_ctx_seed`. After that call, `branch.last_ctx_seed` is the L1 continuation
and takes precedence on the next call. `cxor_count` likewise accumulates on the branch. The branch
is therefore both a sparse lookup overlay and an ordered cursor through successive calculations.

The fields that define these branch semantics are:

- `key`: the branch identity returned to the caller;
- `parent_trunk_hash`: the trunk generation from which it was derived, as a 64-char hex `trunk_hash`;
- `states`: the sparse first-level table of overrides relative to the shared trunk (behavioral,
  not exposed by the REST branch-info DTO);
- `cxor_count`: the number of ordered transformations accumulated in that branch state;
- `last_ctx_seed`: the branch-local seed carried into its next transformation (behavioral, not
  exposed by the REST branch-info DTO);
- `orphan`: whether its parent is no longer the current trunk generation.

- `context_size`: the branch's own logical context exponent. It survives live trunk resize and
  may differ from the live trunk after a historical rewind;
- `rewind` provenance: whether the branch was produced by `POST /branches/{key}/rewind`, and to
  what depth. It survives clone and persistence, and selects rewind-aware behavior at commit.

The REST branch DTO exposes `context_size`, overlay size, the continuation seed, and rewind
provenance in addition to identity, parent, orphan state, and CXOR count.

Retained branches are **ephemeral by contract**. CTAM 0.5.0 does include them in a daemon
checkpoint, but callers cannot regard that as canonical durability: commit, reset, or state load
clears the branch registry, and uncommitted work may be lost. Callers can explicitly release
abandoned work with `DELETE /branches/{key}` or clear all live work with `DELETE /branches`.

### Causal order across the trunk

Trunk history is linear:

```text
trunk generation T
    -> fork candidate A (parent T)
    -> fork candidate B (parent T)
    -> commit A
trunk generation A
```

Commit requires the candidate's `parent_trunk_hash` to equal the current `trunk_hash`. Once A commits,
B was derived from the wrong generation and cannot be adopted. At most one sibling candidate is
committable for a generation. CTAM 0.5.0 clears the entire branch registry on commit, so sibling
work is normally dropped immediately; the lineage rule remains the invariant a caller must use.

This constraint follows directly from the two-layer lookup model. B's sparse entries describe
differences relative to trunk T. After A changes the shared backing table, applying B's L1 overlay
over the new trunk A would no longer reconstruct the state B was calculated against.

This is a compare-against-current-generation rule, not conflict resolution. Concurrent candidate
branches race, and the losing caller must re-fork and replay against the new trunk if its work is
still relevant.

### Causal order within a CTAM branch

A CTAM branch is an L1 overlay and a cursor, not a single digest. Its sparse differences,
`cxor_count`, and prior context seed all carry into the next transformation. Therefore N headers
ahead of the same base must be replayed oldest first along one CTAM branch lineage:

```text
fork from trunk at height h
    -> replay BNG header h+1
    -> replay BNG header h+2
    -> ...
    -> replay BNG header h+N
    -> discard, or commit only an adopted next step
```

With `POST /crypto/cta_sha256`, retain the first result and pass its `branch_key` as the next
request's `clone_from`; retain that successor if another step follows. Explicit branch clients
can instead use `POST /branches/{key}/cxor` repeatedly on the same key. Reordering or independently
forking every header from the trunk changes the input state and therefore the result.

Treat an orphaned CTAM branch as dead. CTAM 0.5.0 persists explicit orphan state and rejects
branch-backed hashing/CXOR with `409 branch-orphaned`; release the branch and rebuild against the
new checkpoint.

## What commit means

For `POST /branches/{key}/commit`, a BNG caller should provide `bng_height` and
`bng_block_hash` together. On success, CTAM 0.5.0 performs the following externally visible
transition:

1. Verify that the branch exists and was derived from the current trunk generation.
2. Fold its accumulated overlay into the trunk.
3. Promote its carried context seed and chain a new `trunk_hash` from the previous one and a
   digest of the committed delta.
4. Record the supplied BNG height/hash as the checkpoint represented by the new trunk.
5. Add one bounded rewind operand when checkpoint metadata is supplied.
6. Clear all retained CTAM branches, including siblings and unrelated work in progress.
7. Attempt to persist the resulting checkpoint.

A successful commit response means the live trunk advanced. Persistence is best effort: an I/O
failure does not reject an already-applied commit. The caller detects this condition through
`state_in_sync` in `/status` and `last_save_error` in `/admin/state`, then performs operational
reconciliation. Omitting BNG checkpoint metadata also clears rewind history, so BNG integrations
should not use the metadata-free commit form. If resize transitions are pending, checkpoint
metadata is mandatory so the prepared size change can be attached to a named child checkpoint.

### Rewind-aware commit

The same route behaves differently for a branch produced by `POST /branches/{key}/rewind`. That
branch carries rewind provenance, which CTAM revalidates against the live journal and uses to
select one of two modes automatically:

| Rewound branch state | Commit request | Result |
|---|---|---|
| Untouched | no checkpoint metadata | **Pure pop:** apply the historical overlay, pop K entries, and restore the target checkpoint, seed, context size, and trunk key. |
| Mutated by CXOR/hashing | replacement `bng_height` + `bng_block_hash` | **Replacement reorg:** pop the replaced suffix, compose it with the dirty overlay, and append one replacement operand relative to the rewind base. |

The second form keeps the replacement tip rewindable. A dirty rewind branch without replacement
metadata is atomically rejected with `409 reorg-metadata-required`; it is never silently treated
as a pure pop. Callers cannot request rewind-aware behavior for an ordinary branch. Both forms
are rejected with `409 mining-job-running` while mining is active; building the rewound branch
itself remains safe.

The resulting trunk — bitspace *and* restored context seed — is bit-identical to what a direct
trunk-rewind primitive would have produced, which is why removing that primitive cost nothing.
See [`state-algebra.md`](state-algebra.md) for why XOR makes that true.

## Expected BNG/CTAM behavior

This section is normative and defines the target relationship between BNG and CTAM.

BNG is the source of truth for blockchain selection. CTAM is derived proof-of-work state whose
trunk mirrors exactly one BNG active-chain prefix. CTAM calculates context-dependent digests and
maintains the shared lookup state; it does not choose the active blockchain, validate
transactions, relay headers, or own the block index.

The expected division is:

- **BNG supplies identity and order:** the candidate header, its parent, its height, its three
  difficulty dimensions, and the selected active-chain ancestry.
- **CTAM supplies effective context:** a private L1 branch overlay over the shared L2 trunk,
  ordered CXOR continuation, CTA-SHA256 calculation, and explicit trunk commit/rewind operations.
- **BNG decides the outcome:** forget speculative work, retain it temporarily to extend a sequence,
  or commit it only after the corresponding block is adopted.

### Expected state transitions by situation

| Situation | CTAM branch behavior | Expected trunk result |
|---|---|---|
| Validate one candidate header | Calculate against effective state representing its BNG parent; check the digest; discard the working branch. | Unchanged. |
| Validate a header whose parent is behind the trunk | Create an empty branch, rewind it to the parent's checkpoint, calculate on it, discard it. The journal is not consumed. | Unchanged. |
| Validate an ordered header batch | Start from a CTAM state matching the batch's known ancestor; carry one retained/cloned branch lineage through headers oldest-first; discard the lineage when evaluation ends. | Unchanged. |
| Evaluate competing BNG side chains | Give each candidate sequence an isolated CTAM branch lineage derived from the same valid base; compare only after replaying each sequence in order; discard all evaluation branches. | Unchanged. |
| Mine the next block | Search from a branch based on the current active-tip trunk; retain only a winning branch; re-check its parent generation before commit. | Commit the winner with its BNG height/hash. |
| Connect a received block to the active tip | Ensure trunk represents the block's active parent; replay the already-validated header into a retained branch; commit that branch. | Advance exactly one BNG block. |
| Disconnect the active tip | Rewind a fresh branch by one commit, then commit it untouched without metadata. | Return exactly one BNG block, or reset at the height-zero boundary. |
| Adopt a reorganization | First let BNG select the new active chain; then either pure-pop to the common ancestor and replay/commit selected headers, or mutate the rewind branch and commit a replacement tip with metadata. Preserve one checkpoint per adopted block where one-block disconnect granularity is required. | End at the new BNG active tip. |
| Start with missing or divergent CTAM state | Compare the CTAM checkpoint with BNG's selected tip; rewind/replay when history permits, otherwise reset and replay ordered headers from the canonical BNG index. | End exactly aligned with BNG. |

The critical separation is **evaluate first, mutate only after adoption**. Header validation,
batch synchronization, and side-chain comparison may create and extend CTAM branches, but none is
permission to move the trunk. Mining a winner and connecting an adopted active-tip block are the
normal forward mutations.

### Expected end-to-end flow

```text
BNG active parent identity
          |
          v
shared CTAM trunk (L2) + private candidate branch (L1)
          |
          v
ordered CTA-SHA256 calculation and target check
          |
          +-- candidate only ----------> discard branch; trunk unchanged
          |
          +-- more headers to test ----> retain/clone lineage; trunk unchanged
          |
          +-- block adopted -----------> re-check parent generation; commit branch
```

For multi-header work, “retain” means retain the cursor needed for the next ordered calculation,
not make the result canonical. For a reorganization, evaluating the alternative and adopting it
are separate phases: evaluation is branch-only; adoption is rewind followed by ordered commits.

### Expected invariants

- Every CTAM calculation must start from effective state that actually represents the candidate's
  BNG parent or agreed ancestor. A convenient but wrong trunk position must never be substituted.
- Stateful proof verification fails closed when the correct parent state or digest cannot be
  established.
- A candidate header check never commits merely because the proof is valid.
- Before commit, re-check that the branch parent still equals the current trunk generation and
  that the trunk checkpoint still names the expected BNG parent.
- Commit exactly one checkpointed branch per adopted block so one disconnect corresponds to one
  rewind operand.
- Serialize trunk commit, reset, resize, and alignment for one BNG node. A branch rewind mutates
  nothing and needs no serialization; the rewind-aware commit that follows it does.
- Never retry an ambiguous state-changing `POST` without first reading status and reconciling.
- Rewind only within retained usable history and never through the height-zero boundary;
  otherwise reset and replay oldest-first. Plan against live `/status.rewind_usable_depth`, and
  assert both tip and target context sizes in the rewind request. A context-size boundary no
  longer ends the runway; retention limits such as `max_backing_drift_bits` still can.
- Never reconstruct historical state by cloning a journaled branch. Its stored values are
  post-commit values, so the clone is an inert view of the *live* trunk — wrong, and plausibly so.
  Use `POST /branches/{key}/rewind`.
- `trunk_hash` **is** a state identity since CTAM 0.7.0: it never repeats, so caching and
  comparing it across blocks is sound, and `parent_trunk_hash == trunk_hash` is a complete
  generation check. It is still not a *chain* identity — BNG cannot derive the hash for a height
  it has not replayed — so rewind targets are named by `(height, block_hash)` as before. It is not
  a *network* identity either; that is `network_s0_hash` (0.7.1), and it is the one value BNG
  computes rather than observes.
- CTAM checkpoint data never overrides BNG chain selection. If CTAM is behind, ahead, or aligned
  to the wrong side chain, derive the repair from BNG's canonical block index.
- Use one CTAM daemon per BNG node. Sharing one trunk across nodes with different active chains
  would make the backing state ambiguous.

The implementation mapping and known gaps are deliberately kept out of this contract. See
[`integration.md`](integration.md) for current BNG/Core status.

## Where everything lives

Four layers, deepest question first. Each page answers one kind of question; if you are looking
in the wrong layer the answer will not be there.

| Layer | Page | Answers |
|---|---|---|
| **Story** | [`diagrams/lifecycle.md`](diagrams/lifecycle.md) | What actually happens, call by call, to one block? **Start here if you are new.** |
| **Contract** | this page | What is CTAM to BNG, and what may a caller do? |
| **Model** | [`ctam-branches-vs-trunk.md`](ctam-branches-vs-trunk.md) | *What* is a branch, a trunk, a commit? |
| | [`state-algebra.md`](state-algebra.md) | *Why* are commit and rewind sound, and what do they cost? |
| **Orchestration** | [`orchestration/`](orchestration/README.md) | What call sequence does BNG perform for a given situation, and what is unresolved about it? |
| **Reference** | [`api/`](api/README.md) | What are the exact routes, bodies, and status codes? |
| **Status** | [`integration.md`](integration.md) | What does the C++ client do *today*, and where does it fall short? |

The orchestration catalogue is where a feature-level question belongs — reorg adoption, restart
recovery, epoch resize. Start at [`orchestration/README.md`](orchestration/README.md); it names
[OUC-004](orchestration/OUC-004-trunk-commit-impact/README.md) as the one to read first.

### API reference pages

- [`api/README.md`](api/README.md) — snapshot index and key concepts
- [`api/SYNC.md`](api/SYNC.md) — snapshot provenance, local adaptations, refresh procedure
- [`api/01-overview.md`](api/01-overview.md) — transport, configuration, versioning, and general concepts
- [`api/02-auth-errors.md`](api/02-auth-errors.md) — status codes, problem details, and validation failures
- [`api/03-admin.md`](api/03-admin.md) — health, status, context size, reset, and persisted state
- [`api/04-branches.md`](api/04-branches.md) — create, list, inspect, clone, and rewind CTAM branches
- [`api/05-branch-operations.md`](api/05-branch-operations.md) — CXOR and commit semantics
- [`api/06-crypto.md`](api/06-crypto.md) — CTA-SHA256 and synchronous mining compatibility
- [`api/07-mining.md`](api/07-mining.md) — asynchronous mining job lifecycle
- [`api/08-data-models.md`](api/08-data-models.md) — request and response DTOs
- [`api/09-examples.md`](api/09-examples.md) — curl and Python examples
