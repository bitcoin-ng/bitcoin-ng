# Reference: the behaviour of the CTAM server 1.0

What the node can rely on from the CTAM server 1.0, and what that changes for GIP-0003. The
details are in [`architecture/`](architecture/README.md); the server's contract is ctam's
`doc/api/README.md`.

## What did not change

Consensus is the same. There are two dials, `nBits` for energy and `nMajorWorkCtxSize` for
memory, and they alternate by the week of the parent's median time past. Memory steps by at most
one, between 27 and 63. Chainwork prices both dials. `nHeight` is in the header. A block's id is
its CTA-SHA256 digest. What changed is how the node reaches the state that digest needs.

## Every block is connected

The server keeps the state of every block it has connected, on every fork, and never moves or
rewrites one. A block is addressed by its hash alone, and every answer about it stays the same
until the server is reset. A fork is a second child of an existing block, and a reorg costs the
server nothing.

The server accepts a header only if its parent is already connected and its digest meets
`nBits`. Every block it holds therefore descends from genesis through connected blocks, and
together they form one tree of branches, with no orphans. Connected means the proof of work holds
against the parent, not that BNG accepts the block. The tree can include branches the node never
follows, or blocks it later rejects on their contents.

The archive server held a single trunk that the node had to keep on its active chain. Everything
built to keep those two in step has no subject left and is gone from the node: the trunk itself,
its locking and generation counter, its write discipline, the chain rebuild and `trunk_hash`. The
node now keeps no server position at all. There is one mutable thing, the node's own chain, and
the server only answers questions about blocks.

## Verifying is connecting

A header is verified by connecting it to its parent. If the digest meets `nBits`, the server keeps
the block; there is no later step to commit or undo. The node reads the answer as one of three
outcomes:

- **valid:** the digest is the block's id;
- **invalid:** the digest misses the target;
- **cannot tell:** the server lacks the parent, cannot be reached, or disagrees with the node on
  height or width.

When the server lacks the parent, the node connects the missing ancestors in order and asks again.
It never sends a header whose parent the server does not hold.

## Mining and the header

Mining is a series of nonce-range searches against any parent, followed by an ordinary connect.
Mining itself keeps nothing on the server.

The nonce is the first field of the 119-byte header, so every CTA-XOR call of the hash depends on
it. No part of the work can be computed once per header and reused across nonces.

## The epoch boundary

The epoch is 1008 blocks on every network; only a regtest run with `-test=epochblocks=N` shortens
it, and its server runs with `--epoch N`. That height is both BNG's retarget boundary and the point
where ctam dumps a complete state, and the node refuses to start against a server on another epoch.

There is no resize call. BNG decides at which boundaries the memory size moves, and writes the new
size into the first header of the epoch. The server reacts when that header arrives:

- **+1:** it keeps the existing memory and seals the added half from the hash of the block six
  before the boundary;
- **−1:** it drops the upper half;
- **0:** nothing changes.

Each fork carries its own size in its own headers, so two forks may cross the same boundary at
different sizes.

## Startup, persistence and identity

At startup the node reads the server's tips, takes the highest one on its own active chain, and
connects every header after it. Nothing is rewound and nothing is reset.

The server writes its own snapshots and comes back from them after a restart, without sealing
again. `-ctamverifychain` resets the server and reconnects the whole chain.

The only network identity is `network_s0_hash`, derived from configuration alone, so it never
moves. The node refuses to start on a mismatch.

## What the server never does

- It never serves state. Seven routes, and none returns a bit of a state or a delta.
- It never decides consensus. It checks the digest against `nBits`, the height, and that the
  width is the parent's or one away at a boundary; whether a step was due is BNG's rule.
- It never depends on which node asks, so several nodes on one network can share one server.

The server is the Rust `ctam` binary. The node does not talk to the Python prototype.

## Behaviours to watch

- **Sealing runs ahead of the boundary.** The server starts sealing for one size up as soon as
  it connects the block six before the end of the epoch, whether or not the epoch grows. The
  first header of a grown epoch normally finds the cells ready. One 16 MiB cell takes about
  0.12 s and cells seal in parallel, so even a header that has to wait costs well under a second
  at today's sizes.
- **"Cannot tell" is a normal outcome.** The node must handle it on every path without crashing
  and without punishing a peer.

With the trunk gone, the node is a client that sends headers and gets digests back. The design
work that remains is consensus, the epoch boundary, and handling "cannot tell".
