# 0016 — Take the CTAM round trip out from under `cs_main`

Status: backlog
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)

`CheckCtamProofOfWork` makes an HTTP call to the server while holding
`cs_main`.

## Steps

1. Measure what the call costs under the lock.
2. Decide how to narrow it.

## Done when

The measurement is recorded and the decision is in the code.
