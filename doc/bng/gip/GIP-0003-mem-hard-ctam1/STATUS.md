# GIP-0003 on the CTAM server 1.0 — open work

## Bugs

### The node crashes on a headers message while the CTAM server is unreachable

When the server cannot be reached, `ContextualCheckBlockHeader` returns `state.Error`
("ctam-unavailable"), not an invalid state. `ProcessHeadersMessage` returns early only on an
invalid state, so it falls through to `assert(pindexLast)` with a null pointer. One HEADERS
message from any peer while the server is down aborts the node. Fix: return whenever the batch was
not processed, and treat "server unreachable" as a retry, not a peer fault.

### A header that arrives too early is refused forever

A header rejected as `time-too-new` is cached as invalid, and the same bytes get
`duplicate-invalid` from then on. The passage of time makes such a header valid, but the node will
never accept it. Do not cache rejections that time can cure.

### A memory dial at its floor stalls difficulty recovery

At the smallest memory size the memory dial cannot step down, so its retarget boundary adjusts
nothing and the energy dial is not consulted either. On a chain that runs slow, recovery can take
years. Candidate fix: hand a pinned dial's boundary to the other dial. This is a consensus change.

## Open work

### Restate the consensus rules from first principles

One self-contained statement of what makes a block valid under GIP-0003: the two dials, the
alternation, the identity, the chainwork.

### Finish the header identity change

The nonce now comes first and the id is the CTA-SHA256 digest. Pin the byte-order test vectors in
both the node and the test solver, and regenerate every cached or hard-coded block hash.

### Take the CTAM round trip out from under `cs_main`

`CheckCtamProofOfWork` makes an HTTP call to the server while holding `cs_main`. Measure what that
costs, then decide how to narrow it.

### Bound what a peer can make the node do during header presync

During presync the memory dial is not constrained, and presync discards the data needed to derive
the real difficulty schedule. A peer can claim header chains the node cannot cheaply check.

### Bring BNG's CTAM documents up to ctam 1.0

`doc/ctam/` and `CLAUDE.md` still describe the archive server: trunk, commits, rewinds,
fast-forward. Rewrite them for the seven-route server.
