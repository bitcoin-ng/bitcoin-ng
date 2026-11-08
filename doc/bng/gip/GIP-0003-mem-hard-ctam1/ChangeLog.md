# GIP-0003 on the CTAM server 1.0 — ChangeLog

What has landed on `feat/GIP-0003-mem-hard-ctam1` since the node moved to the CTAM server 1.0.
Open work is in [`STATUS.md`](STATUS.md); how the result behaves is in
[`reference-ctam-1.0-behavior.md`](reference-ctam-1.0-behavior.md).

Consensus is unchanged: the two dials, their alternation by week, the memory step, the chainwork,
and the block id as its CTA-SHA256 digest are as GIP-0003 defined them. Everything below changes
how the node reaches the state that digest needs, and what the header looks like.

---

## 2026-11-08

### Tests and documents

- **Functional framework on the new routes.** The framework and the block solver talk to the
  seven routes. The solver searches with `POST /mine`, and when the server lacks a parent it walks
  back until `GET /blocks/{hash}/context` answers. The trunk helpers are removed; the network
  identity check keeps only `network_s0_hash` and its fixed vectors (`ed3fb6bc7b`).
- **Test port tracked here.** The per-test port of the functional suite moved from ctam to this
  directory, where it belongs as BNG's work (`8ff7a911de`, `d89f1a5af1`).
- **Documents for the new model.** The predecessor directory is archived. This directory gained
  its architecture pages, the reference page, a short `STATUS.md`, and the test reports
  (`c4840a06db`, `9cc2248271`).

## 2026-11-01

### The node talks to the CTAM server 1.0

One change replaced the archive client (`aecdff113b`).

- **Verifying is connecting.** A header is verified by connecting it to its parent on the server.
  The answer is valid, invalid, or cannot tell, read from the error code. When the server lacks the
  parent, the node connects the missing ancestors in order and asks again.
- **Mining by nonce ranges.** The miner calls `POST /mine` with one nonce range after another, then
  connects the header it gets back like any other.
- **Startup connects what the server lacks.** The node reads the server's tips, takes the highest
  one on its active chain, and connects every header after it.
- **The trunk is gone.** Its chain-following hooks, mutexes, branch cache, chain rebuild and
  generation counter are removed; the commit deletes about 6,300 lines and adds 1,300.
- **The client has seven routes.** `CtamRestClient` covers the seven routes and dispatches on the
  server's error codes.

### The header and the identity

- **Nonce first.** `CBlockHeader` serializes `nNonce` as its first field, so every CTA-XOR call of
  the hash depends on the nonce. The proof of work is CTA-SHA256 applied twice (`aecdff113b`).
- **B_0 is the blob.** Every network sets `ctam_init_b0_with_random_blob_seed = true`, so the state
  before genesis is the seed blob. Regtest's genesis is re-mined against it. The startup check
  compares `network_s0_hash` with the server's `GET /info` (`aecdff113b`).

### One epoch on every network

- **1008 blocks everywhere.** Regtest uses the same one-week, 1008-block epoch as every other
  network, in place of its 4-block retarget. Retargeting stays off by default on regtest, so its
  context stays at $2^{27}$ bits (`aecdff113b`).
- **No resize call.** The first header of an epoch carries the new `nMajorWorkCtxSize`, and the
  server resizes when that header arrives (`aecdff113b`).

### The server is the Rust binary

- **Rust server in tests.** The test bootstrap starts `target/release/ctam` of the ctam checkout,
  or the binary `CTAM_SERVER_BIN` names (`4f9620ac37`).
