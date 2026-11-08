# 0003 — A mutated copy of a block may mark the honest block invalid

Status: todo, needs a debug run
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

## Steps

1. Run `p2p_invalid_block.py` alone with `-debug=validation` and read where
   the index of the mutated block gets `BLOCK_FAILED_VALID`.
2. Compare BNG's order of block checks with Core's. BNG runs every cheap
   check before the CTAM round trip, which may have moved the mutation check.
3. Fix so a mutated block never marks its header's index failed.

## Done when

`p2p_invalid_block.py` passes over both transports.
