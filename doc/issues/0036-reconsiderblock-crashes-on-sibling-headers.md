# 0036 — `reconsiderblock` stops a regtest node when two headers share an invalid parent

Status: backlog
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: `test/functional/rpc_invalidateblock.py`,
[question 1 of issue 0032](0032-test-questions-for-the-user.md)

## What was seen

On 2026-12-27, in a draft of the `rpc_invalidateblock.py` case for a
reconsidered parent, node 0 stopped on an assertion in
`ChainstateManager::CheckBlockIndex` (`src/validation.cpp`): "The failed mask
cannot be set for blocks without invalid parents."

The sequence: two headers, neither with block data, are children of the tip.
An ancestor of the tip is invalidated, then reconsidered through one of the
two headers. `Chainstate::ResetBlockFailureFlags` clears the flag from that
header, its ancestors and its descendants; the other header is none of these
and keeps its flag under a parent that is valid again.

Both functions are Bitcoin Core's, unchanged. The check runs only where
`-checkblockindex` is on, which is the default on regtest alone. Whether Core
30.0 stops in the same way was not tried.

## Steps

1. Reproduce in a test of its own, and try the same sequence on Core 30.0.
2. If Core stops too, decide whether BNG fixes it or follows Core.

## Done when

The sequence has a test, and the node keeps running through it.
