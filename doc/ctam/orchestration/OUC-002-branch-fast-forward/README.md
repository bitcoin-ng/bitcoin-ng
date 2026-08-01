# OUC-002 — branch fast-forward

Bring a cold CTAM daemon up to a local blockchain that already exists. The trunk sits at the zero
state (height 0), BNG has N blocks on disk, and nothing about them needs *deciding* — they are
already the node's chain. This is pure catch-up, not validation.

a. Create one branch off the trunk.

b. Advance that branch through the N block headers, oldest-first, computing one CTA-SHA256 per
   header. The branch carries `last_ctx_seed` forward, so the sequence chains exactly as the
   blocks do — this is the whole point: N hashes, one branch, no trunk involvement.

c. Commit once, at the end, with the checkpoint metadata of block N.

## What we do today instead

`CtamRestClient::ReplayAndCommitRun()` is documented as "one `keep_branch=true` replay + one
commit per step" — branch, commit, branch, commit, N times over. Same in the Python test client.
Called from [`ctam_sync.cpp:114`](../../../../src/node/ctam_sync.cpp) and `:136` for startup
alignment.

The reason it is shaped that way is worth writing down: **commit clears all retained branches**,
siblings and unrelated work included ([`../../README.md`](../../README.md), commit semantics step
6). So once you commit you have no branch left to continue on, and the loop is forced.
Fast-forward avoids it by simply not committing until the end.

Clearing is intended behaviour, not an accident: a branch forked from a superseded trunk
generation is an overlay with no surviving base to interpret it against, so there is nothing
worth keeping. See [OUC-004](../OUC-004-trunk-commit-impact/README.md).

## Three things to settle before this replaces the loop

i.   **Rewind operands.** Only commits carrying `bng_height` + `bng_block_hash` become rewind
     operands, and the stack is bounded (`rewind_history_depth`, default 288 since CTAM 0.6.0,
     was 16). One commit for the whole run means one operand: you can rewind to *before* the
     run, never into it. For
     genesis-up catch-up that is fine. For a mid-chain fast-forward it is a real loss — possibly
     segment the run so a commit lands every so often.

ii.  **Context size.** CTAM 0.5.0 specifies that a branch owns and preserves its logical size
     across live trunk resize. That makes the segmentation rule explicit: end and commit the run
     before an epoch transition, resize the live/prepared trunk, then create a new branch at the
     new size. A single existing branch cannot adopt the live trunk's new size. This is one
     branch + one commit per constant-size segment — still O(epochs) rather than O(blocks). See
     also
     [OUC-005](../OUC-005-context-resize-and-stale-work/README.md).

     Resize history remains path-dependent across an intermediate shrink, so the run must apply
     each epoch's size in order and must not jump directly to the tip's size.

iii. **Crash mid-run.** Branch state is ephemeral, so an interrupted fast-forward leaves the
     trunk exactly where it started rather than half-advanced. That is arguably the better
     failure mode, but it means no partial progress survives a restart.

## See also

- [`tests.md`](tests.md) — coverage and current status
- [`../OUC-001-branch-rewinding/README.md`](../OUC-001-branch-rewinding/README.md) — the backward
  counterpart
- [`reorg-n-ctam-orchestration.md`](../../../bng/gip/accepted/GIP-0003-dual-mining-difficulty/reorg-n-ctam-orchestration.md)
  — reorg adoption is this use case preceded by a rewind to the common ancestor
