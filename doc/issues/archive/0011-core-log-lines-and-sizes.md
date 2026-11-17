# 0011 — Tests that wait for Core's log lines and byte sizes

Status: done
GIP: [GIP-0003 on the CTAM server 1.0](../../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [the run of 2026-11-08 19:11](../../gip/GIP-0003-mem-hard-ctam1/tests/reports/2026-11-08-1911-functional.md)

- `feature_cltv.py` and `feature_dersig.py` wait for Core's log line
  `<hash>, bad-version(…)`. BNG logs "invalid block header received
  (bad-version(…), …)".
- `rpc_getblockfrompeer.py` passes its prune height now, and fails on a second
  size: 434 against 467.

## Steps

Change each expectation to what BNG does, computed where the test can compute
it, as for `p2p_ibd_stalling.py`.

## Done when

The three tests pass.
