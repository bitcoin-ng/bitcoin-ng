# GIP-0003 on the CTAM server 1.0

**Status**: architecture
**Created**: 2026-11-08
**Succeeds**: [`../archived/GIP-0003-dual-mining-difficulty/`](../archived/GIP-0003-dual-mining-difficulty/README.md)

---

GIP-0003 prices a BNG block in two currencies: energy, as `nBits`, and memory, as
`nMajorWorkCtxSize`. A block's id is its CTA-SHA256 digest, taken against the state its parent
left in the CTAM server. This directory describes GIP-0003 as it runs on the CTAM server 1.0,
the Rust `ctam` binary. Work for it happens on the branch `feat/GIP-0003-mem-hard-ctam1`.

- [`architecture/`](architecture/README.md): epochs and the two dials, the epoch boundary, the
  header and the block identity, and how the node uses the server. It also says what changed from
  the archive server.
- [`reference-ctam-1.0-behavior.md`](reference-ctam-1.0-behavior.md): what the node can rely on
  from the CTAM server 1.0, and what that changes for GIP-0003, in one page.
- [`STATUS.md`](STATUS.md): open work.
- [`ChangeLog.md`](ChangeLog.md): what has landed.
- [`api-update-and-consensus-sync.md`](api-update-and-consensus-sync.md): the work plan that
  keeps the node in step with the server's contract and with its own tests.
- [`tasks/`](tasks/kanban.yaml): the kanban board of work units that span more than one change.
- [`tests/`](tests/README.md): test runs and their reports.

The server's own contract is ctam's `doc/api/README.md`, and its model is ctam's `doc/wiki/`.

## How to write in this directory

Name ctam's documents by their path in the ctam repository, and do not link across repositories.
The predecessor in `archived/` is a record, not a source: take nothing from it that the code or
ctam's documents do not confirm.
