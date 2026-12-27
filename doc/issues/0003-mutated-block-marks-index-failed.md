# 0003 — A mutated copy of a block may mark the honest block invalid

Status: todo
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: `test/functional/p2p_invalid_block.py` (CVE-2012-2459)

## What was seen

In the functional run of 2026-11-08 17:29, `p2p_invalid_block.py` timed out
on "Test accepting original block after rejecting its mutated version". The
node log shows three rejections `bad-txns-inputs-duplicate`, then `block3`'s
`bad-cb-amount`. Then the original block's header arrives (a 121-byte
`headers` message) and the node never asks for the block: nothing about it is
logged again until the test gives up after 5 s.

Bitcoin Core recognizes a block whose merkle root was kept by duplicating
transactions as mutated (`BLOCK_MUTATED`), and does not mark its index
failed, so the honest block with the same header is accepted later. A node
that does not ask for the honest block has, most likely, marked that index
failed.

## What the run of 2026-12-27 showed

The index is not marked failed. The node recognizes the mutated copy
("Block mutated: bad-txns-duplicate") and returns from the `block` message
handler (`src/net_processing.cpp`) without removing its request for that
block from the peer. Core removes it there
(`RemoveBlockRequest(pblock->GetHash(), ...)`); the line went with
`GetHash()`. The block stays in flight from that peer, so when the honest
block's header arrives the node asks for nothing.

A peer without `noban` is disconnected for the mutated block, which clears
its requests; the block is then fetched from another peer. The request stays
stuck only for a peer the node may not disconnect, as in the test.

Seen in the same log, not yet explained: the node asked the `noban` peer 939
times in 125 ms for the block with a duplicated input, which fails
`CheckBlock` each time without its index being marked failed.

## Steps (superseded by the finding above: remove the request for a mutated block)

1. Run `p2p_invalid_block.py` alone with `-debug=validation` and read where
   the index of the mutated block gets `BLOCK_FAILED_VALID`.
2. Compare BNG's order of block checks with Core's. BNG runs every cheap
   check before the CTAM round trip, which may have moved the mutation check.
3. Fix so a mutated block never marks its header's index failed.

## Done when

`p2p_invalid_block.py` passes over both transports.
