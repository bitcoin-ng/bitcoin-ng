# The node and the CTAM server

How the node uses the CTAM server 1.0, and the behaviours that follow from it. The contract is
ctam's `doc/api/README.md`. The server is the Rust `ctam` binary; the node never talks to the
Python prototype.

## The server keeps every block, and never moves one

The server holds an overlay for every block it has connected, on every fork. A block is addressed
by its hash alone. Its overlay is never written again, so every answer about a block stays the
same until the server is reset. There is no current position, no tip of the server's own, and no
route to rewind, fast-forward or commit.

The node no longer keeps any server state in step with its active chain:

- a reorg costs the server nothing;
- a fork is a header whose parent already has a child;
- the node never has to steer the server to a block before asking about it.

## Connecting is verifying

`POST /blocks/connect` hashes a header against its parent's context and, if the digest meets
`nBits`, keeps the result as the block's overlay. Verification is that call; there is nothing
afterwards to commit. The node sorts the answer into three outcomes:

| Answer | Outcome |
| --- | --- |
| `201`, or `already-connected` with the hash | valid; the hash is the block id |
| `bad-pow` | invalid; the header is rejected |
| `parent-not-connected` | cannot tell; the node connects the missing ancestors in order and asks again, up to the [repair limit](#a-running-node-repairs-at-most-two-epochs) |
| `bad-height`, `bad-width` | cannot tell; the node and the server disagree |
| no answer, a 5xx | cannot tell; the server is unavailable |

"Cannot tell" neither accepts the header nor punishes the peer. The node dispatches on the
`code` in the error body, never on the status alone.

Because a header is accepted only when its parent is connected, the server's blocks form one tree
of branches rooted at genesis, with no orphans. Connected means the proof of work holds against the
parent, not that the node accepts the block, so the tree can include branches the node never
follows. `POST /admin/reset` forgets everything but genesis and the base states on disk.

## Mining is nonce ranges

The node builds a header on the parent it extends and calls `POST /mine` with one nonce range
after another until one passes. Mining keeps nothing on the server. The node then connects the
header it got back, exactly as it would a header from a peer. The server runs one search at a
time and answers a second one with `already-mining`. If the server does not hold the parent, the node
connects the parent's lineage from its index and searches again, up to the
[repair limit](#a-running-node-repairs-at-most-two-epochs).

## A running node repairs at most two epochs

When a connect or a search answers `parent-not-connected`, the node walks back from the parent
through its index, asking the server for each block's context and counting the blocks it lacks.
It connects them, oldest first, and repeats the call.

The count has a limit, the constant `CTAM_REPAIR_MAX_EPOCHS` (2) times the retarget interval. When
the walk passes it, the node connects nothing, logs an error and fails the call: mining returns an
RPC error, and verification answers "cannot tell". The operator restarts the node, because startup
connects the whole active chain with no limit.

The limit keeps the repair, which runs inside the call that found the parent missing, to a known
size. A server that lacks more than two epochs has lost its store, and that is repaired at startup,
before the node serves anything.

## Startup connects what the server lacks

The node checks `network_s0_hash` on `GET /info` and refuses to start on a mismatch. It then reads
the server's tips from `GET /blocks`, takes the highest tip that lies on its own active chain, and
connects every header after it, in order. A tip that is not on the node's chain is a branch the
server holds and nothing more. Nothing is rewound and nothing is reset.

With `--data-dir` the server comes back from disk with genesis, the base states and the blocks
whose snapshots were written. Without it a restart starts from genesis alone, and the node restores
the server by connecting its chain again.

`-ctamverifychain` resets the server and reconnects the whole chain. A mismatch shows up as a
different digest for some block.

## The server never serves state

No route returns a bit of a state or of a delta, and the only thing the server hashes is a
119-byte header. A context is $2^{n}$ bits, too large to move, and a short payload hashed against
it could leak the state through the digest. The node needs only digests and never asks for more.

## One server, several nodes

Since the server holds every branch and no answer depends on who asked, nodes on one network can
share one server and get the same id for every header.
