# Archive

Superseded GIP-0003 documents. **Nothing here is normative.** Kept for provenance — so a decision's
history is recoverable and so old links resolve to a forwarding address rather than a 404.

Two kinds of file live here:

- **Stubs** — the document's content moved into the current structure. What remains is a
  section-by-section map to where each part went. Read the destination, not the stub.
- **Records** — the document is complete and worth reading as written, but describes a finished
  activity rather than the current rules. Banner at the top says so.

| File | Kind | Superseded by |
|---|---|---|
| [`2026-03-23-two-lane-nMemBits.md`](2026-03-23-two-lane-nMemBits.md) | record | [`../README.md`](../README.md) — the original accepted GIP text, describing a two-lane `nMemBits` model with SHA256d/CTAM switching that was never implemented |
| [`identity-hash-vs-pow-hash.md`](identity-hash-vs-pow-hash.md) | stub | [`../spec/03-block-identity.md`](../spec/03-block-identity.md) |
| [`HasValidProofOfWork-vs-ContextualCheckBlockHeader.md`](HasValidProofOfWork-vs-ContextualCheckBlockHeader.md) | stub | [`../spec/02-work-requirements.md`](../spec/02-work-requirements.md) |
| [`unified-pow-check.md`](unified-pow-check.md) | stub | [`../spec/02-work-requirements.md`](../spec/02-work-requirements.md), [`../spec/07-p2p-headers.md`](../spec/07-p2p-headers.md) |
| [`add-block-height-into-header.md`](add-block-height-into-header.md) | stub | [`../spec/04-header-format.md`](../spec/04-header-format.md), [`../architecture/10-trunk-and-branches.md`](../architecture/10-trunk-and-branches.md) |
| [`reorg-n-ctam-orchestration.md`](reorg-n-ctam-orchestration.md) | stub | [`../architecture/12-orchestration.md`](../architecture/12-orchestration.md) |
| [`reorg-todo.md`](reorg-todo.md) | record | The completion record for the orchestration layer: items 1–36 and decisions D1–D7, all closed |
| [`open-work-items-post-reorg.md`](open-work-items-post-reorg.md) | stub | [`../STATUS.md`](../STATUS.md) |
| [`broken-design.md`](broken-design.md) | stub | Various; was a repository-root scratch list |

## Rule for this directory

An archived document is **truncated to a stub or banner-marked as a record**. It is not left at full
length and un-flagged. Four documents in this directory were previously cited as authorities by live
documents while being marked retired — that is worse than deleting them, and it is what this rule
exists to prevent.
