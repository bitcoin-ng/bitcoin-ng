# GIP-0003 on the CTAM server 1.0

**Status**: architecture
**Created**: 2026-11-08
**Succeeds**: [`../GIP-0003-dual-mining-difficulty/`](../GIP-0003-dual-mining-difficulty/README.md)

---

This directory continues GIP-0003 after the node moved from the archive CTAM server, with its
trunk, branches and rewinds, to the CTAM server 1.0. Work for it happens on the branch
`feat/GIP-0003-mem-hard-ctam1`.

## What changed underneath

The consensus of GIP-0003 is unchanged: two dials, `nBits` and `nMajorWorkCtxSize`, alternating by
the parity of the parent's median time past, and a block id that is its CTA-SHA256 digest. What
changed is how the node reaches the CTAM state a digest needs.

- **The archive server** held one trunk that the node had to keep on its active chain: commit on
  connect, rewind on disconnect, fast-forward on startup, and a resize call at the boundary. Most
  of [`../GIP-0003-dual-mining-difficulty/architecture/`](../GIP-0003-dual-mining-difficulty/architecture/)
  and most of its open items exist because of that trunk.
- **The CTAM server 1.0** keeps the state every connected block leaves and never moves one. A
  header is verified by connecting it to its parent, a fork is a second child, and a restart
  connects what the server lacks. It has seven routes and serves no state. The first header of an
  epoch carries the new memory size; there is no resize call. The contract is ctam's
  `doc/proposals/CTAM-0009/README.md` and `doc/api/README.md`.

The node's side of that move is the plan in
[`../GIP-0003-dual-mining-difficulty/architecture/17-ctam-1-client.md`](../GIP-0003-dual-mining-difficulty/architecture/17-ctam-1-client.md).
Its steps 1 to 5 are in the tree: the bootstrap, nonce first, the seven-route client, verifying by
connect, mining by nonce ranges, starting by connecting what the server lacks, and one epoch
length on every network. The bootstrap now starts the Rust `ctam` binary, or the one
`CTAM_SERVER_BIN` names, and falls back to the Python prototype. Steps 6 and 7, the functional
suite and the documents, are open.

## What carries over

- **Normative:** [`spec/`](../GIP-0003-dual-mining-difficulty/spec/) of the predecessor, except
  where a section describes the trunk. Its rationale, analysis and ChangeLog stay where they are
  as the record.
- **Superseded:** the predecessor's architecture documents on the trunk, its write discipline,
  locking around it, the chain rebuild and `trunk_hash`.
- **Open work:** [`STATUS.md`](STATUS.md) here. Every item still open in the predecessor's
  tracker is listed there under its original id, as open, done or no longer applicable under the
  CTAM server 1.0.

## How to write in this directory

The predecessor's five rules apply unchanged
([README](../GIP-0003-dual-mining-difficulty/README.md), "How to write in this directory"), with
one addition: name ctam's documents by their path in the ctam repository, and do not link across
repositories.
