# 0007 — Sort the server's refusal of a seventeenth branch

Status: blocked on ctam choosing the error code
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: ctam's open issue "At most 16 branches"

ctam's open issue adds `--max-branches`, default 16, and a refusal for the
connect that would open the seventeenth branch. The code of that refusal is
not chosen yet. When it lands, the node has a new answer to sort.

## Steps

1. When ctam settles the code, decide whether the node reads it as invalid,
   or as "cannot tell".
2. Add it to `StatusOf` in `src/node/ctam_miner.cpp` and to the client's
   dispatch.

## Done when

The node sorts the refusal, and a test sees it.
