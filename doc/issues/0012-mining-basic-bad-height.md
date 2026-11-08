# 0012 — `mining_basic.py` fails on `bad-height`

Status: todo, needs a debug run
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [the run of 2026-11-08 19:11](../gip/GIP-0003-mem-hard-ctam1/tests/reports/2026-11-08-1911-functional.md)

Past its two fixed checks (the one-epoch interval and `bad-blk-length` for an
empty block), `mining_basic.py` fails later: the server refuses a header with
`bad-height`. The cause is not classified.

## Steps

1. Run `mining_basic.py` alone and find the header the server refuses.
2. Classify the cause in [`../gip/GIP-0003-mem-hard-ctam1/tests/causes.md`](../gip/GIP-0003-mem-hard-ctam1/tests/causes.md) and fix it.

## Done when

`mining_basic.py` passes.
