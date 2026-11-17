# 0010 — Finish the header identity change

Status: todo
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [`../gip/GIP-0003-mem-hard-ctam1/tests/causes.md`](../gip/GIP-0003-mem-hard-ctam1/tests/causes.md) (`assumeutxo-hashes`),
`src/kernel/chainparams.cpp`

The nonce now comes first and the id is the CTA-SHA256 digest. Test data that
carries a block hash written before that change is wrong.

## What is left

- Regtest's assumeutxo entry at height 200, for the fuzz target, is marked
  stale in `src/kernel/chainparams.cpp`. The fuzz binary is not in the ctest
  suite, so it is read from a 200-block CTAM-mined regtest chain.
- Height 299 and `rpc_dumptxoutset.py` are done (run of 2026-11-08 21:50).

## Steps

1. Pin the byte-order test vectors in both the node and the test solver.
2. Read the hash at 200 from a 200-block chain and write it into
   `chainparams.cpp`.
3. Regenerate every other cached or hard-coded block hash a failing test
   names.

## Done when

The height-200 entry is no longer stale, and the vectors pin the byte order
on both sides.
