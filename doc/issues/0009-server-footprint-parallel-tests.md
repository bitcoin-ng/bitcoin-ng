# 0009 — Measure the server's footprint, then run more tests in parallel

Status: backlog
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: `PARALLEL_SAFE_SCRIPTS` in `test/functional/test_runner.py`

The functional suite runs most tests one at a time, so a full run takes hours.
`PARALLEL_SAFE_SCRIPTS` is justified by the archive server's memory growth,
which the CTAM server 1.0 may not have.

## Steps

1. Measure the 1.0 server's resident memory over a functional test, one node
   and several.
2. If it holds steady, widen `PARALLEL_SAFE_SCRIPTS` and compare the run time.

## Done when

The list is justified by a measurement of the 1.0 server.
