# OUC-002 — branch fast-forward

Bring a cold CTAM daemon up to a local blockchain that already exists. The trunk sits at the zero
state (height 0), BNG has N blocks on disk, and nothing about them needs *deciding* — they are
already the node's chain. This is pure catch-up, not validation.

a. Create one branch off the trunk.

b. Advance that branch through the N block headers, oldest-first, computing one CTA-SHA256 per
   header. The branch carries `last_ctx_seed` forward, so the sequence chains exactly as the
   blocks do — this is the whole point: N hashes, one branch, no trunk involvement.

c. Pop-commit once, at the end, with the checkpoint metadata of block N.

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
     operands, and the stack is bounded (`rewind_history_depth`, default 16). One commit for the
     whole run means one operand: you can rewind to *before* the run, never into it. For
     genesis-up catch-up that is fine. For a mid-chain fast-forward it is a real loss — possibly
     segment the run so a commit lands every so often.

ii.  **Context size.** GIP-0003 moves `nMajorWorkCtxSize` at epoch boundaries, and the daemon
     requires the request's context size to equal the live one. `POST /admin/context-size` says
     it "affects all branches and the trunk"; whether a branch's accumulated state stays
     meaningful across a mid-run resize is not documented either way. If it does not, the run has
     to be segmented at epoch boundaries — one branch + one commit per constant context size.
     Still O(epochs) commits rather than O(blocks). See also
     [OUC-005](../OUC-005-context-resize-and-stale-work/README.md).

     Two things there now bear on this directly. A shrink prunes a surviving branch's overlay
     without telling anyone, so a run that spans a shrink is corrupt rather than merely
     invalidated — segmenting is the safe reading until proven otherwise. And resize is
     **path-dependent across a shrink**, so the run must apply each epoch's size in order and
     must not jump to the tip's.

iii. **Crash mid-run.** Branch state is ephemeral, so an interrupted fast-forward leaves the
     trunk exactly where it started rather than half-advanced. That is arguably the better
     failure mode, but it means no partial progress survives a restart.

## See also

- [`tests.md`](tests.md) — coverage and current status
- [`../OUC-001-branch-rewinding/README.md`](../OUC-001-branch-rewinding/README.md) — the backward
  counterpart
- [`reorg-n-ctam-orchestration.md`](../../../bng/gip/accepted/GIP-0003-dual-mining-difficulty/reorg-n-ctam-orchestration.md)
  — reorg adoption is this use case preceded by a rewind to the common ancestor
