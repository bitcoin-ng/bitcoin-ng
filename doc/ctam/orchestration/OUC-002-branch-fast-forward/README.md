# OUC-002 — branch fast-forward

Bring a cold CTAM daemon up to a local blockchain that already exists. The trunk sits at the zero
state (height 0), BNG has N blocks on disk, and nothing about them needs *deciding* — they are
already the node's chain. This is pure catch-up, not validation.

The shape that first suggests itself, and does not survive contact with the trunk's identity:

a. Create one branch off the trunk.

b. Advance that branch through the N block headers, oldest-first, computing one CTA-SHA256 per
   header. The branch carries `last_ctx_seed` forward, so the sequence chains exactly as the
   blocks do — N hashes, one branch, no trunk involvement.

c. Commit once, at the end, with the checkpoint metadata of block N.

## Implemented — one hash, one commit

`CtamRestClient::ReplayAndCommitRun()`
([`ctam_client.cpp`](../../../../src/crypto/ctam_client.cpp)) is this use case, and it does **not**
do (a)–(c). It hashes each header on its own overlay over the trunk its predecessor committed, and
commits each under that block's own `(bng_height, bng_block_hash)`. Called from
[`ctam_sync.cpp`](../../../../src/node/ctam_sync.cpp) for startup alignment and for the
single-block active-tip commit.

**Why the economical shape is wrong.** `trunk_hash` chains one link per commit over a digest of
that commit's delta. Composing N blocks into one commit produces one link over a composed delta:
the same trunk bits and the same block ids as N links would, and a different identity. A node that
caught up this way could not be compared against a node that mined the same chain, which is the
whole use for the value. The reasoning is in
[16-trunk-hash-and-overlays.md](../../../gip/archived/GIP-0003-dual-mining-difficulty/architecture/16-trunk-hash-and-overlays.md);
BNG shipped the composed shape first and found it by writing the comparison.

**Commits are therefore O(blocks).** That is the cost of the property, and it is paid in
`save_state()` calls rather than in commits as such — see constraint (iii).

Note what does *not* need working around any more: **commit clears all retained branches**,
siblings and unrelated work included ([`../../README.md`](../../README.md), commit semantics step
6), which is why a composed run had to hold one branch to the end. Committing per block simply
creates the next overlay off the trunk; creating a branch is O(1).

Clearing is intended behaviour, not an accident: a branch forked from a superseded trunk
generation is an overlay with no surviving base to interpret it against, so there is nothing
worth keeping. See [OUC-004](../OUC-004-trunk-commit-impact/README.md).

## The three constraints, and how each was settled

i.   **Rewind operands — settled.** Only commits carrying `bng_height` + `bng_block_hash` become
     rewind operands, and the stack is bounded (`rewind_history_depth`, default 288 since CTAM
     0.6.0, was 16). One commit for the whole run would mean one operand: you could rewind to
     *before* the run, never into it. One commit per block means one operand per block, so a
     288-entry journal is a 288-block window with no coarse interior anywhere in it, and a
     caller can name any height inside it.

ii.  **Context size — settled per block.** A branch owns and preserves its logical size across a
     live trunk resize, so an existing branch cannot adopt the live trunk's new size.
     `ReplayAndCommitRun()` resizes the live trunk with `AdminResizeContext()` immediately before
     the block that needs the new size, and that block's own checkpoint commit consumes the
     transition — the post-commit status check rejects a run that lets it leak into a later
     commit, and refuses to stack a resize onto an unattached transition. See
     [OUC-005](../OUC-005-context-resize-and-stale-work/README.md).

     Resize history remains path-dependent across an intermediate shrink, so the run applies
     each epoch's size in order and never jumps directly to the tip's size.

iii. **Crash mid-run — accepted as-is.** Branch state is ephemeral, so an interrupted
     fast-forward leaves the trunk on the last block it committed: a shorter prefix of the same
     chain, which the next startup alignment replays forward. Per-block commits make that prefix
     as long as it can be — at most one block's work is lost.

     This is also the one thing a server-side run endpoint would have to state explicitly. Such
     an endpoint would apply N discrete commits and call `save_state()` once, which is the same
     N links and N journal entries for one write — but a crash then loses the unsaved tail rather
     than one block. Alignment repairs exactly that on the next start; the endpoint has to say so
     rather than leave it inferred. Tracked as GIP-0003 STATUS X-11.

## See also

- [`tests.md`](tests.md) — coverage and current status
- [`../OUC-001-branch-rewinding/README.md`](../OUC-001-branch-rewinding/README.md) — the backward
  counterpart
- [`reorg-n-ctam-orchestration.md`](../../../gip/archived/GIP-0003-dual-mining-difficulty/architecture/12-orchestration.md)
  — reorg adoption is this use case preceded by a rewind to the common ancestor
