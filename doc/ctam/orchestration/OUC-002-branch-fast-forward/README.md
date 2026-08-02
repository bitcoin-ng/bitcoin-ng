# OUC-002 — branch fast-forward

Bring a cold CTAM daemon up to a local blockchain that already exists. The trunk sits at the zero
state (height 0), BNG has N blocks on disk, and nothing about them needs *deciding* — they are
already the node's chain. This is pure catch-up, not validation.

a. Create one branch off the trunk.

b. Advance that branch through the N block headers, oldest-first, computing one CTA-SHA256 per
   header. The branch carries `last_ctx_seed` forward, so the sequence chains exactly as the
   blocks do — this is the whole point: N hashes, one branch, no trunk involvement.

c. Commit once, at the end, with the checkpoint metadata of block N.

## Implemented — as segmented fast-forward

`CtamRestClient::ReplayAndCommitRun()`
([`ctam_client.cpp:974`](../../../../src/crypto/ctam_client.cpp)) is this use case, resolved
against the three constraints below rather than as the single-commit ideal above. Within one
segment it does exactly (a)–(c): one branch, chained forward with `clone_from`, each spent
branch deleted, one commit at the end carrying the segment's last checkpoint. Across segments it
repeats that. Called from [`ctam_sync.cpp:168`](../../../../src/node/ctam_sync.cpp) and `:193`
for startup alignment, and `:265` for the single-block active-tip commit.

A segment ends at whichever comes first:

- `MAX_REPLAY_SEGMENT_BLOCKS = 16` blocks;
- a caller-marked epoch boundary (`CtamReplayStep::starts_new_epoch`);
- a change in `major_ctam_difficulty_context_size`;
- the start of the **granular tail** — the final 16 blocks of the run are one commit each, so
  ordinary near-tip rewinds retain per-block granularity.

Commits are therefore O(segments + 16), not O(blocks).

The reason a naive loop was ever forced is worth keeping: **commit clears all retained branches**,
siblings and unrelated work included ([`../../README.md`](../../README.md), commit semantics step
6). So once you commit you have no branch left to continue on. Fast-forward avoids it by not
committing until the end of a segment.

Clearing is intended behaviour, not an accident: a branch forked from a superseded trunk
generation is an overlay with no surviving base to interpret it against, so there is nothing
worth keeping. See [OUC-004](../OUC-004-trunk-commit-impact/README.md).

## The three constraints, and how each was settled

i.   **Rewind operands — settled by segmenting.** Only commits carrying `bng_height` +
     `bng_block_hash` become rewind operands, and the stack is bounded
     (`rewind_history_depth`, default 288 since CTAM 0.6.0, was 16). One commit for the whole
     run would mean one operand: you could rewind to *before* the run, never into it. For
     genesis-up catch-up that is fine; for a mid-chain fast-forward it is a real loss. Resolved
     by capping a segment at `MAX_REPLAY_SEGMENT_BLOCKS = 16` and keeping the last 16 blocks
     one commit each, so the near-tip window — the only one a normal reorg touches — is
     block-granular.

     **Still open:** the journal is now 288 deep but the granular tail is still 16. Whether
     they should match is priced (~10 ms and ~1.78 MiB per retained commit) but not decided;
     see [`add-block-height-into-header.md` §4.4](../../../bng/gip/accepted/GIP-0003-dual-mining-difficulty/add-block-height-into-header.md).

ii.  **Context size — settled as the segmentation rule.** A branch owns and preserves its
     logical size across live trunk resize, so a single existing branch cannot adopt the live
     trunk's new size. `ReplayAndCommitRun()` therefore ends a segment at every context change
     and every caller-marked epoch boundary, resizes the live trunk with `AdminResizeContext()`,
     and starts a new branch at the new size. The transition is prepared against the segment's
     parent and **must** be consumed by that segment's own checkpoint commit — the post-commit
     status check rejects a run that lets it leak into a later segment, and refuses to stack a
     resize onto an unattached transition. See
     [OUC-005](../OUC-005-context-resize-and-stale-work/README.md).

     Resize history remains path-dependent across an intermediate shrink, so the run applies
     each epoch's size in order and never jumps directly to the tip's size.

iii. **Crash mid-run — accepted as-is.** Branch state is ephemeral, so an interrupted
     fast-forward leaves the trunk at the last committed segment boundary rather than
     half-advanced within a segment. No partial progress inside a segment survives a restart.
     That is the better failure mode, and segmenting bounds how much is lost.

## See also

- [`tests.md`](tests.md) — coverage and current status
- [`../OUC-001-branch-rewinding/README.md`](../OUC-001-branch-rewinding/README.md) — the backward
  counterpart
- [`reorg-n-ctam-orchestration.md`](../../../bng/gip/accepted/GIP-0003-dual-mining-difficulty/reorg-n-ctam-orchestration.md)
  — reorg adoption is this use case preceded by a rewind to the common ancestor
