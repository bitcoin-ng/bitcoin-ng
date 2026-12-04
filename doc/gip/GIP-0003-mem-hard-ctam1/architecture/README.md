# Architecture

How GIP-0003 works on the CTAM server 1.0. ctam's own documents are the source of truth for the
server; these pages say what the node does with it.

- [Epochs and the two dials](epochs-and-dials.md): the 1008-block epoch, the time-based
  adjustment week, and how the two meet.
- [The epoch boundary](epoch-boundary.md): the width change travels in the header, sealing on
  +1, and forks that cross a boundary at different widths.
- [The header and the block identity](header-and-identity.md): the 119-byte header with the nonce
  first, the id that is the digest, and which side checks which field.
- [The node and the CTAM server](node-and-server.md): connect as verification, mining by nonce
  ranges, startup, and what the server never serves.
- [State identity and recompute](state-identity-and-recompute.md): $I_0$, the network identity,
  $I_e$ for each base state, and the recompute mode that derives the stored chain from $B_0$
  again. Accepted, not implemented.

## What changed

**The server no longer follows the node's chain.** It used to hold one trunk that the node had to
keep on its active chain, by committing on connect, rewinding on disconnect and fast-forwarding on
startup. Now it keeps the state every connected block leaves and never moves one. A reorg, a
fork and a restart all became ordinary connects, so the orchestration around them has no subject
left: the trunk, its locking, the chain rebuild and the trunk hash.

**Verification is a connect.** The node asks the server to connect a header to its parent and
reads the digest back. There is no later step to commit or undo.

**The width change travels in the header.** No resize call exists. The first header of an epoch
carries the new `nMajorWorkCtxSize`, and the server resizes, and seals on growth, when that header
arrives. Each fork crosses a boundary at its own width.

**One epoch length on each side, and the node checks it.** Every network has a 1008-block epoch,
and that boundary is both BNG's retarget height and ctam's base-state height. Regtest alone may
shorten it with `-test=epochblocks=N`, $12 \le N \le 1008$, for tests that cross boundaries; its
server then runs with `--epoch N`. At startup the node refuses a server whose `epoch_blocks` is not
its retarget interval, on every network.

**The nonce comes first.** Every CTA-XOR call now depends on the nonce, so no part of the hash
can be computed once per header and reused.

**The server is the Rust binary.** The node and its tests talk to `ctam`, never to the Python
prototype.
