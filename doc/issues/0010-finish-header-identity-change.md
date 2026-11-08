# 0010 — Finish the header identity change

Status: todo
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [`../gip/GIP-0003-mem-hard-ctam1/tests/causes.md`](../gip/GIP-0003-mem-hard-ctam1/tests/causes.md) (`assumeutxo-hashes`),
`src/kernel/chainparams.cpp`

The nonce now comes first and the id is the CTA-SHA256 digest. Test data that
carries a block hash written before that change is wrong.

## What is left

- Regtest's assumeutxo entries at heights 200 and 299, for the fuzz target and
  `feature_assumeutxo.py`, are marked stale in `src/kernel/chainparams.cpp`.
  The hashes come from the functional chain, so they are read from a run.
- `rpc_dumptxoutset.py` expects a hash (run of 2026-11-08 19:11).

## Steps

1. Pin the byte-order test vectors in both the node and the test solver.
2. Read the hashes at 200 and 299 from a functional run and write them into
   `chainparams.cpp`.
3. Regenerate every other cached or hard-coded block hash a failing test
   names.

## Done when

`feature_assumeutxo.py` and `rpc_dumptxoutset.py` pass, and the vectors pin
the byte order on both sides.
