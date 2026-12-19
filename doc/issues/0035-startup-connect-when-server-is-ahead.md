# 0035 — A node start sends its whole chain when the server holds blocks past its tip

Status: backlog
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [the node and the CTAM server](../gip/GIP-0003-mem-hard-ctam1/architecture/node-and-server.md),
[issue 0030](archive/0030-port-large-archive-ctam-tests.md)

`ConnectCtamToActiveTip` (`src/node/ctam_sync.cpp`) starts from the highest of
the server's tips that lies on the node's active chain. When no tip does, it
starts from genesis and sends every header of the chain, each answered
`already-connected`.

No tip lies on the active chain whenever the server holds a block past the
node's tip on the same branch. Two ordinary ways to get there:

- the node is killed and comes back below the height it had reached, which the
  server had already connected;
- `invalidateblock`, with no block mined on the shorter chain.

Seen 2026-12-18 in `ctam_server_store.py`: a node killed at height 75 came
back at 74 and logged `Connected 74 block(s) the CTAM server did not have`.
The server had all of them. The cost is one round trip a block, on every such
start, and the log line reports blocks as missing that were not.

## Steps

1. Find the start point without relying on the tips alone: ask the context
   route for the active tip first, and walk back only while the server answers
   404, as `CtamMissingLineage` does.
2. Measure both ways on a long chain before choosing: an empty server makes
   the walk back cost a second round trip a block.
3. Count in the log line only the blocks the server answered `201` for.
4. `ctam_server_store.py`: the start after a kill, and one after
   `invalidateblock` alone, connect 0 blocks.

## Done when

A node that starts on a server holding its whole chain connects no block,
whatever else the server holds, and the test says so.
