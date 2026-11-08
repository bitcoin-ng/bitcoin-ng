# 0027 — Reactivate the signet and testnet4 tests

Status: blocked on GIP-0008 deciding the future of signet and testnet4
GIP: [GIP-0008 BNG public test network](../gip/GIP-0008-bng-public-test-network/README.md)
Related: [0001](0001-ctam-server-per-network.md)

A CTAM server starts only from a genesis mined for the CTA-SHA256 identity.
Mainnet and testnet3 were mined again for it; signet and testnet4 were left as
Bitcoin defines them, and their tests are off.

## Steps

1. **Genesis.** Mine signet's and testnet4's genesis for the CTA-SHA256
   identity, or the genesis of whichever network replaces them; set the nonce
   and `hashGenesisBlock` in `src/kernel/chainparams.cpp`, and add the 119-byte
   header to `GENESIS_HEADERS` in `test/ctam/ctam_server_bootstrap.py`.
   - Signet, at `0x1e0377ae`, takes about a minute: nonce 514549 gives
     `0000028cb324ddc21092a9933419892df389b5d5baff237b2772399450dde7dd`
     (mined 2026-11-08, then reverted to keep signet as Bitcoin defines it).
   - Testnet4, at Bitcoin's `0x1d00ffff`, needs about 2^32 digests, some 75
     hours at 16,000 a second; a BNG genesis at `0x1f00ffff`, as mainnet and
     testnet3 have, takes seconds but changes its `powLimit`.
2. **Skips.** Remove the network from `DEFERRED_NETWORKS` in
   `test/ctam/ctam_server_bootstrap.py`. Until then the functional framework
   skips `feature_signet.py` and `tool_signet_miner.py`.
3. **Unit suite.** Remove `testnet4_miner_tests` from the
   `set_tests_properties(... DISABLED TRUE)` in `src/test/CMakeLists.txt`. Its
   server port is assigned: testnet4 8083, signet 8084 (`CtamTestServerPort`
   in `src/test/util/setup_common.cpp`).

## Done when

`feature_signet.py`, `tool_signet_miner.py` and `testnet4_miner_tests` run
and pass.
