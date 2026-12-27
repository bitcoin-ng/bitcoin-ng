# 0012 — `mining_basic.py` fails on `bad-height`

Status: done
GIP: [GIP-0003 on the CTAM server 1.0](../../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [the run of 2026-11-08 19:11](../../gip/GIP-0003-mem-hard-ctam1/tests/reports/2026-11-08-1911-functional.md)

Past its two fixed checks (the one-epoch interval and `bad-blk-length` for an
empty block), `mining_basic.py` fails later: the server refuses a header with
`bad-height`.

## What was found

The test built a header from `getblocktemplate` field by field and left
`nHeight` at 0; it fills BNG's header fields from the template now (run of
2026-11-08 21:50). Four checks later it stops on
[`rejected-header-cache`](../../gip/GIP-0003-mem-hard-ctam1/tests/causes.md#rejected-header-cache):
a refused header, submitted again, gets `duplicate-invalid` where the test
expects its reason.

## Steps

1. Follow the answer to question 1 of issue 0032, in the test or the node.

## Done when

`mining_basic.py` passes.

Done 2026-12-27: the node no longer remembers refused headers, and
`mining_basic.py` passes.
