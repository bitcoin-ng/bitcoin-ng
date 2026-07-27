# The life of a block, in pictures

This is the short version of [`lifecycle.md`](../lifecycle.md) — the same story, told as a
deck. One idea per diagram, read top to bottom. The prose doc remains the long version; when
the two disagree, the prose doc wins.

The arc: who owns what (1), the shape every sequence shares (2), then the six flows in
order (3–11), then how to read a failure (12) and a one-canvas recap (13).

Like the source doc, this is **descriptive, not normative**. Where a flow is not implemented
yet, the diagram says so and names the use case that owns it.

## Colour semantics

The same vocabulary runs through every diagram, so a shape means the same thing on slide 13
as it did on slide 1:

| | Meaning |
|---|---|
| blue | BNG — the controller: it decides, and it issues every call |
| purple | CTAM — the state server, and the calls made against it |
| **green cylinder** | the trunk: committed context, checkpointed, with its rewind journal |
| dashed yellow | a branch overlay — ephemeral, forkable, free to throw away |
| red | a mutation, a hazard, or a failure path |
| grey dashed edge | a read, or a step that changes nothing shared |
| **thick red edge** | the commit — the only arrow that mutates anything shared |

---

## 1 — Who owns what: BNG controls, CTAM holds the PoW state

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

![Ownership: BNG controls, CTAM holds the PoW state](01-ownership.png)

<sub>[`01-ownership.d2`](01-ownership.d2) · [SVG](01-ownership.svg)</sub>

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

Same shape as Flow 1, one prefix. Check the gap is within `rewind_depth`, fork an empty branch
`R`, rewind it back to the header's parent, and hash with `clone_from: R`. The fold lands in
`R`'s overlay: the trunk is untouched and the rewind journal is not consumed. This is where
the trunk being in the wrong place stops being fatal.

**Today:** not implemented. The daemon primitives exist as of CTAM 0.4.0; no BNG caller uses
them. See [OUC-001](../../orchestration/OUC-001-branch-rewinding/README.md).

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
it one commit, and commits *that* — pop mode, which the daemon infers rather than taking as a
flag. Commit exactly one checkpointed branch per adopted block, so that one disconnect
corresponds to one rewind operand. At height 1 there is nothing to pop: the height-zero
boundary is `POST /admin/reset`, not a rewind.

**Today:** implemented, but the disconnect path calls the retired `POST /admin/trunk/rewind`
and 404s against a 0.4.0 daemon. See [`integration.md`](../../integration.md).

![Connect and disconnect](07-connect-disconnect.png)

<sub>[`07-connect-disconnect.d2`](07-connect-disconnect.d2) · [SVG](07-connect-disconnect.svg)</sub>

## 8 — A reorg is those two, composed, in this order and no other

Pop-commit back to the common ancestor, *then* connect the selected chain oldest-first, one
commit per block. Never interleaved, never reversed. BNG chooses first; CTAM never decides a
tip.

![A reorg, worked through](08-reorg.png)

<sub>[`08-reorg.d2`](08-reorg.d2) · [SVG](08-reorg.svg)</sub>

## 9 — Flow 5: the two things that invalidate everything

Both are machine-wide, both take the write lock, and neither can be prevented by a caller
mid-sequence. The asymmetry in the third row is the whole point: a trunk commit clears every
branch and the caller finds out immediately, while a context resize lets branches **survive,
silently pruned** to the new address space — and the caller does not find out at all. A
surviving-but-pruned branch is worse than a cleared one: the call succeeds and the answer is
wrong.

That is why [OUC-005](../../orchestration/OUC-005-context-resize-and-stale-work/README.md)
exists. A resize is the quieter of the two hazards, and the harder to detect.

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
path-independent but shrink is not, so jumping straight to the tip's size diverges. The same
rule governs the rewind journal: an epoch boundary inside a folded segment makes those
operands unusable, and the runway ends at the resize.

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
rather than crowded onto one canvas, which is what slides 4, 6, 10 and 12 do.

One D2 gotcha, learned the hard way here: `direction` is only honoured at the **root** of a
file. Setting it inside a container is silently ignored, and the container inherits the root's
direction instead.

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
