# The life of a block, in pictures

This is the short version of [`lifecycle.md`](../lifecycle.md) — the same story, told as a
deck. One idea per diagram, read top to bottom. The prose doc remains the long version; when
the two disagree, the prose doc wins.

The arc: the two layers and the two things called a branch (1a), who owns what (1b), the shape
every sequence shares (2), then the six flows in order (3–11), then how to read a failure (12)
and a one-canvas recap (13).

Slides 1a–8 and 11 are the plot — what actually happens to a block. Slides 9, 10 and 12 are the
side story: what invalidates work, what an epoch boundary demands, and how to read a failure.
That is detail you want when writing a caller, not when following the arc; skip them on a first
read.

Like the source doc, this is **descriptive, not normative**. Where a flow is not implemented
yet, the diagram says so and names the use case that owns it.

## The word "branch", twice

Read slide 1a before anything else. The deck uses one word for two different things, and every
later slide assumes the distinction:

| | **BNG branch** — a side chain | **CTAM branch** |
|---|---|---|
| What it is | a competing sequence of block headers | a sparse overlay of the context bits that differ from the trunk, plus an ordered calculation cursor |
| Where it lives | on disk, in the block index | in memory, keyed by `branch_key` |
| How it ends | in its own **block tip** | in nothing — it is discarded, or folded into the trunk by a commit |
| Who resolves it | consensus, by accumulated work | nobody: a CTAM branch never picks a tip and never votes |
| How many | one active chain, plus whatever side chains a node has seen | many at once, and one BNG block can unfold a whole tree of them |

So the two layers nest rather than mirror each other: **one block in the BNG tree can require a
whole tree of CTAM branches to evaluate**, of which at most one is ever committed — and only
after BNG has already adopted that block. The full statement of this rule is
[`ctam-branches-vs-trunk.md` §12](../../ctam-branches-vs-trunk.md#12-ctam-branches-are-not-blockchain-branches).

From slide 2 onwards, **branch means the CTAM sense** unless a slide says *side chain* or
*block tip*.

## Colour semantics

The same vocabulary runs through every diagram, so a shape means the same thing on slide 13
as it did on slide 1a:

| | Meaning |
|---|---|
| blue | BNG — the controller: it decides, and it issues every call |
| **solid blue box** | a block in the BNG block tree; a thick border marks a tip, a dashed border a candidate that does not exist yet |
| purple | CTAM — the state server, and the calls made against it |
| **green cylinder** | the trunk: committed context, checkpointed, with its rewind journal |
| dashed yellow | a CTAM branch overlay — ephemeral, forkable, free to throw away |
| red | a mutation, a hazard, or a failure path |
| grey dashed edge | a read, or a step that changes nothing shared |
| **thick red edge** | the commit — the only arrow that mutates anything shared |

---

## 1a — Two layers, and two different things called a branch

Two layers, stacked, not two halves of one thing. The **BNG layer** is blocks: genesis, block A,
block B, and then a fork — block C on the active chain, block S on a side chain, each ending in
its own **block tip**. That layer is durable, it lives in the block index, and it is the only
layer consensus can see. The **CTAM layer** is context bits: one **trunk**, a dense
`2^context_size` table parked on exactly one block of the active chain, and around it however
many **branch overlays** the node currently needs. That layer is in memory, and nothing in it
picks a tip.

The link between them is the checkpoint. The trunk carries one `bng_height` / `bng_block_hash`
pair, so it is parked on exactly one block, and only a commit moves it.

Under each block, the CTAM layer unfolds a tree. To evaluate candidate block D the node forks
straight off the trunk — `V` to verify a header, `W` to search a nonce range, `W'` a clone of
`W` on another range. To evaluate side-chain block S, whose parent is behind the trunk, it forks
`R` and rewinds it back to block B, then replays S onto it as `B1`. That is five overlays for
two blocks, none of them consensus state, and at most one of them ever commits.

That is the asymmetry to hold on to: a BNG branch is *resolved* — consensus picks one by work. A
CTAM branch is *evaluated and then thrown away*, unless BNG has already adopted the block it
stands for.

![Two layers, and two different things called a branch](01-two-layers_1.png)

<sub>[`01-two-layers_1.d2`](01-two-layers_1.d2) · [SVG](01-two-layers_1.svg)</sub>

## 1b — Who owns what: BNG controls, CTAM holds the PoW state

BNG is the controller. It owns the block index and the chainstate, it decides whether a header
is valid and which block is the tip, and it issues every call in the order it chooses. CTAM is
a server: it holds the context memory the memory-hard PoW needs, runs CTA-SHA256 over it, and
answers with numbers — a digest, a context size, the checkpoint it is parked on, an HTTP status.
It never returns accept or reject, and it never calls BNG.

Inside CTAM, writes go in one direction. The CTA-SHA256 kernel reads and writes the branch
overlay — each injection round feeds SHA-256 working variables through `cxor`. The overlay
stores a bit only where it differs from the trunk, and reads through to the trunk on a miss
without ever writing back. Only `POST /branches/{key}/commit` writes the trunk, and BNG issues
it only after it has already decided to adopt the block.

That leaves two stores — BNG's block index and CTAM's trunk — with no transaction spanning
both. They stay aligned only because BNG commits and then re-reads `GET /status`, which is what
most of the rest of this story is about.

![Ownership: BNG controls, CTAM holds the PoW state](01-two-layers_2.png)

<sub>[`01-two-layers_2.d2`](01-two-layers_2.d2) · [SVG](01-two-layers_2.svg)</sub>

## 2 — Get to the right state, calculate, and only then commit

Every interesting sequence in the system is the same three moves in some order: **get to the
right state** (fork a branch, rewinding or replaying onto it if the trunk is in the wrong
place), **calculate on that branch**, and — only if BNG has decided to adopt the block —
**commit**. Only the last arrow mutates anything shared. Everything above it is free to fail,
race, or be thrown away.

![The three moves](02-three-moves.png)

<sub>[`02-three-moves.d2`](02-three-moves.d2) · [SVG](02-three-moves.svg)</sub>

## 3 — Flow 1: validating a header from a peer

The common case, and the one that must never move the trunk. Confirm the context size and
that CTAM's checkpoint is this header's parent, hash the header's work bytes with
`keep_branch: false`, compare the digest against the header's claim and the energy target,
then accept or reject. Nothing to undo either way.

`context_size_difficulty` is required and must equal the live `context_size`. A `422` here is
always a client wiring fault — CTAM refuses rather than resizing itself, deliberately, so that
a peer on the wrong retarget schedule fails loudly instead of quietly moving
consensus-critical memory.

**Today:** implemented by `CtamMiningBackend::VerifyHeader()`.

![Validating a peer header](03-validate-peer-header.png)

<sub>[`03-validate-peer-header.d2`](03-validate-peer-header.d2) · [SVG](03-validate-peer-header.svg)</sub>

## 4a — Flow 2: the header's parent is behind the trunk tip

Same shape as Flow 1, one prefix. Check the gap is within `rewind_usable_depth`, derive the two
checkpoint sizes from BNG ancestry, fork an empty branch `R`, assert those sizes, rewind it back
to the header's parent,
and hash with `clone_from: R`. The fold lands in
`R`'s overlay: the trunk is untouched and the rewind journal is not consumed. This is where
the trunk being in the wrong place stops being fatal.

**Today:** implemented. `CtamMiningBackend::VerifyHeaderOnce()`
([`ctam_miner.cpp:423`](../../../../src/node/ctam_miner.cpp)) forks the disposable branch,
asserts both checkpoints' context sizes, rewinds, and hashes with `clone_from`. It first checks
the distance against `rewind_usable_depth` and refuses rather than guessing.
See [OUC-001](../../orchestration/OUC-001-branch-rewinding/README.md).

![Validating off the tip](04-off-tip-validation_1.png)

<sub>[`04-off-tip-validation_1.d2`](04-off-tip-validation_1.d2) · [SVG](04-off-tip-validation_1.svg)</sub>

## 4b — Flow 2: the parent is on a side chain, not just behind

If the parent is on a side chain rather than simply behind, rewind to the last common ancestor
and then replay the competing headers forward on `R` with `keep_branch: true`, oldest first,
chaining each call's `branch_key` into the next `clone_from`. Still nothing committed — BNG
has not chosen yet.

![Replaying a side chain](04-off-tip-validation_2.png)

<sub>[`04-off-tip-validation_2.d2`](04-off-tip-validation_2.d2) · [SVG](04-off-tip-validation_2.svg)</sub>

## 5 — Flow 3: mining, and adopting the winner

The one flow that is *supposed* to move the trunk forward. Start a search with
`keep_branch: true`, poll it (the worker holds only a read lock per 1024-nonce chunk, so
`/status` stays responsive), independently replay the solved header to verify it, and only
then commit the winning branch.

Only a winner may be retained: failed, stopped, and exhausted searches keep no branch.

**Today:** implemented by `CtamMiningBackend::SolveHeader()`.

![Mining](05-mining.png)

<sub>[`05-mining.d2`](05-mining.d2) · [SVG](05-mining.svg)</sub>

## 6a — A trunk commit is a global event

Every other branch in the machine dies with the commit, including validation work in flight on
another code path. That is correct, not a limitation — an orphaned overlay has no surviving
base to interpret it against. The next call against a dead branch returns **409, not 404**.
See [OUC-004](../../orchestration/OUC-004-trunk-commit-impact/README.md).

![Commit blast radius](06-commit-blast-radius_1.png)

<sub>[`06-commit-blast-radius_1.d2`](06-commit-blast-radius_1.d2) · [SVG](06-commit-blast-radius_1.svg)</sub>

## 6b — Always send both checkpoint fields

A commit without `bng_height` and `bng_block_hash` still advances the trunk — and clears the
entire rewind journal. It is not merely "a commit that skipped some metadata"; it costs the
node its recovery runway, and the only way back is a reset and a full replay.

![Checkpoint fields](06-commit-blast-radius_2.png)

<sub>[`06-commit-blast-radius_2.d2`](06-commit-blast-radius_2.d2) · [SVG](06-commit-blast-radius_2.svg)</sub>

## 7 — Flow 4: connect and disconnect are mirror images

Connecting hashes onto a retained branch and commits it. Disconnecting forks a branch, rewinds
it one commit, and commits *that* untouched without metadata — pure pop, which the daemon infers
rather than taking as a flag. Commit exactly one checkpointed branch per adopted block, so that one disconnect
corresponds to one rewind operand. At height 1 there is nothing to pop: the height-zero
boundary is `POST /admin/reset`, not a rewind.

**Today:** implemented on the branch API — `RewindDisconnectedBlock()` for the single-block pure
pop, `CommitReorgPivot()` for the replacement-tip shape
([`ctam_sync.cpp:279`, `:317`](../../../../src/node/ctam_sync.cpp)).
See [`integration.md`](../../integration.md).

![Connect and disconnect](07-connect-disconnect.png)

<sub>[`07-connect-disconnect.d2`](07-connect-disconnect.d2) · [SVG](07-connect-disconnect.svg)</sub>

## 8 — Staged reorg: pure-pop, then connect

Pure-pop back to the common ancestor, *then* connect the selected chain oldest-first, one commit
per block. CTAM 0.5.0 can alternatively commit a mutated rewind branch as an atomic replacement
tip; BNG must preserve the per-block rewind granularity it needs. BNG chooses first; CTAM never
decides a tip.

![A reorg, worked through](08-reorg.png)

<sub>[`08-reorg.d2`](08-reorg.d2) · [SVG](08-reorg.svg)</sub>

## 9 — Flow 5: commit and resize are different global events

Both take the machine write lock, but CTAM 0.5.0 separates their effects. A trunk commit clears
every branch from the old generation. A context resize changes the live/prepared logical size
while preserving every existing branch's own size, effective view, overlay, and seed. Wrong-size
work against a selected branch fails with `422`; paired tip preconditions catch stale trunk
identity when clients send them.

That is why [OUC-005](../../orchestration/OUC-005-context-resize-and-stale-work/README.md)
records the remaining client scheduling and ownership questions.

![The two invalidations](09-invalidation-hazards.png)

<sub>[`09-invalidation-hazards.d2`](09-invalidation-hazards.d2) · [SVG](09-invalidation-hazards.svg)</sub>

## 10a — The required sequence at an epoch boundary

Read the header's `nMajorWorkCtxSize`, compare it against `GET /status`, `POST
/admin/context-size` if they differ, and *then* hash. Get that order backwards and the digest
is computed against the wrong address space, with nothing in the response to say so.

![Resize before hashing](10-epoch-resize_1.png)

<sub>[`10-epoch-resize_1.d2`](10-epoch-resize_1.d2) · [SVG](10-epoch-resize_1.svg)</sub>

## 10b — Replaying across several epochs: apply each size in order

When replaying across several epochs, apply each epoch's size **in order**. Growth is
path-independent but shrink is not, so jumping straight to the tip's size diverges. CTAM 0.5.0
journals those ordered resize transitions, so rewind can traverse the same epoch boundaries and
restore the historical branch size.

![Ordered replay across epochs](10-epoch-resize_2.png)

<sub>[`10-epoch-resize_2.d2`](10-epoch-resize_2.d2) · [SVG](10-epoch-resize_2.svg)</sub>

## 11 — Flow 6: starting up, the only flow that diagnoses its direction

BNG's chainstate and CTAM's `--state-path` are two stores with no shared transaction, so on
restart neither knows which is stale until they are compared. Read `GET /status` and route on
the answer: equal, behind, ahead, diverged, or beyond the runway.

*Ahead* is the common direction, not the rare one: mining commits the CTAM winner before BNG
finishes body validation and flush, so at runtime CTAM is routinely ahead of BNG's durable tip,
and a crash lands in that window by default. That was considered and deliberately not fixed —
an oversized ahead-gap simply falls through to reset + replay, which is slower but loses
nothing, because BNG is the source of truth and headers replay losslessly from the block index.

**Today:** implemented by `EnsureCtamAlignedTo()`, called from `init.cpp` after the block index
loads and before mining or inbound blocks are accepted. See
[OUC-003](../../orchestration/OUC-003-restart-reconciliation/README.md).

![Startup reconciliation](11-startup-reconciliation.png)

<sub>[`11-startup-reconciliation.d2`](11-startup-reconciliation.d2) · [SVG](11-startup-reconciliation.svg)</sub>

## 12a — Reading a failure: the codes that mean "something moved"

A `422` is a wiring fault: resize first, and never relax the check. A `409` means somebody
else moved while you were working — which branch of it you got tells you whether to re-fork,
re-read `/status` and retry, stop a mining job, or fall back to reset and replay. Note that a
branch destroyed by a commit is **409, not 404**.

![409 and 422](12-error-recovery_1.png)

<sub>[`12-error-recovery_1.d2`](12-error-recovery_1.d2) · [SVG](12-error-recovery_1.svg)</sub>

## 12b — The failures that are not a 409

A `404` on rewind means the jump exceeds `rewind_depth` — reset and replay. Two more symptoms
are not HTTP errors at all: `state_in_sync: false` means a commit applied but did not persist
(save to surface the I/O error; the commit itself stands), and an ambiguous transport failure
on a `POST` means the request may already have executed. **Never blindly retry a `POST`** —
read `/status` and reconcile. Only idempotent `GET`s are safely retried.

The full server-side taxonomy is in [`api/02-auth-errors.md`](../../api/02-auth-errors.md).

![404 and the quiet failures](12-error-recovery_2.png)

<sub>[`12-error-recovery_2.d2`](12-error-recovery_2.d2) · [SVG](12-error-recovery_2.svg)</sub>

## 13 — The whole arc, on one canvas

Which flows read through the trunk and which are allowed to move it, and what each mutation
costs. Flows 1, 2 and the search half of Flow 3 run entirely on branches. The adopt half of
Flow 3, all of Flow 4, and Flow 6 commit — and every one of those commits fires one of the two
Flow 5 invalidations.

![The whole arc](13-whole-arc.png)

<sub>[`13-whole-arc.d2`](13-whole-arc.d2) · [SVG](13-whole-arc.svg)</sub>

---

## Regenerating the diagrams

The `.d2` files are the only hand-edited source here. The `.svg` and `.png` are build
artifacts — but they are committed, so the diagrams render in plain Markdown viewers (GitHub,
IDE preview) without anyone installing the D2 toolchain.

```sh
./build.sh
```

That delegates to [`../build-d2.sh`](../build-d2.sh), the one real rendering implementation
shared by every diagram folder here. It needs:

- **`d2`** (`brew install d2`) to compile `.d2` → `.svg`. Without it the script falls back to
  the `terrastruct/d2:latest` container:
  ```sh
  docker run --rm -v "$PWD:/work" -w /work terrastruct/d2:latest d2 in.d2 out.svg
  ```
- **`rsvg-convert`** (`brew install librsvg`) to rasterize `.svg` → `.png`. This is preferred
  over D2's own PNG export, which needs a headless browser; librsvg is small, reliable, and
  decodes the fonts D2 embeds in the SVG. If it is missing the script still writes the SVGs and
  warns that the PNGs went stale.

Two conventions worth keeping:

- **A `.d2` change without its regenerated `.svg`/`.png` twin is an incomplete change.** If a
  diff touches one and not the other, a build step was skipped.
- Each `.d2` file declares its own classes rather than importing a shared palette, so every
  diagram is readable standalone. Keep the colour semantics in the table above consistent when
  adding one.

To insert a new idea in the middle, renumber the tail — do not use decimals or letters. A
single idea that is naturally two beats may be split into `NN-slug_1.d2` / `NN-slug_2.d2`
rather than crowded onto one canvas, which is what slides 1, 4, 6, 10 and 12 do.

Two D2 gotchas, both learned the hard way here:

- `direction` is only honoured at the **root** of a file. Setting it inside a container is
  silently ignored, and the container inherits the root's direction instead.
- The default engine, dagre, lays two containers joined by cross edges out *diagonally*. Where
  the point of a diagram is that the containers are stacked — slide 1a — the file asks for ELK
  itself:
  ```
  vars: { d2-config: { layout-engine: elk } }
  ```
  That is per-file and needs no build-script flag. Everything else in the deck is dagre, which
  packs a single flow more tightly.

## Related documentation

- [`lifecycle.md`](../lifecycle.md) — the source doc these diagrams retell, in full prose
- [`README.md`](../../README.md) — the contract these flows must obey
- [`ctam-branches-vs-trunk.md`](../../ctam-branches-vs-trunk.md) — the branch/trunk model the
  diagrams assume
- [`state-algebra.md`](../../state-algebra.md) — why rewind and commit are sound, and what they
  cost
- [`integration.md`](../../integration.md) — which of these flows the C++ client actually
  performs today
- [`orchestration/README.md`](../../orchestration/README.md) — the per-situation catalogue,
  including OUC-001, OUC-003, OUC-004 and OUC-005 as referenced above
- [`api/02-auth-errors.md`](../../api/02-auth-errors.md) — the full server-side error taxonomy
  behind slides 12a and 12b
