# 0004 — The low-work header prefilter is off on min-difficulty networks

Status: blocked on a decision
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [0017](0017-bound-header-presync.md), `test/functional/p2p_headers_sync_with_minchainwork.py`

## What was seen

`p2p_headers_sync_with_minchainwork.py` expects nodes started with
`-minimumchainwork=0x1f` and `0x1000` to ignore a 14-block chain as low-work.
In the run of 2026-11-08 17:29 they accepted its headers instead: 15
`headers` messages each, and no "Ignoring low-work" line.

`ProcessHeadersMessage` in `src/net_processing.cpp` calls
`TryLowWorkHeadersSync` only when `!consensus.fPowAllowMinDifficultyBlocks`,
and regtest allows min-difficulty blocks, so on regtest the prefilter never
runs and `-minimumchainwork` does not stop a header chain. Bitcoin Core has no
such condition. The message the test waits for was also reworded, to
"Ignoring low-work tentative header run", and Core's presync module
(`headerssync.cpp`) is gone.

Chainwork itself is not the cause: at the floor memory size a block's proof is
its energy proof alone (`GetBlockProof` in `src/chain.cpp`), 2 on regtest as
in Core.

## Decision needed

Should the prefilter run on every network, as in Core, or stay off where
min-difficulty blocks are allowed? The test follows the answer: it either
waits for the new message, or is replaced by one on a network without
min-difficulty blocks.
