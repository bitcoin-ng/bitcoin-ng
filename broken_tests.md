# Broken tests

TODO checklist of currently-broken tests, so they're tracked in one place instead of
being re-discovered from scratch each time someone runs the suite. Check an item off
once it passes again in a plain `./run-all-tests.sh` run; if the fix changes the
root cause analysis, update the linked doc too.

## cpp-unit-tests (`ctest`, via `./run-all-tests.sh cpp-unit-tests`)

Root cause (single, shared): a hardcoded expected chain-tip hash in
`TestChain100Setup` no longer matches the CTAM-mined chain. See
[doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/fixes/cpp-unit-tests.md](doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/fixes/cpp-unit-tests.md).

- [ ] `blockchain_tests`
- [ ] `blockfilter_index_tests`
- [ ] `blockmanager_tests`
- [ ] `coinstatsindex_tests`
- [ ] `disconnected_transactions`
- [ ] `interfaces_tests`
- [ ] `miniminer_tests`
- [ ] `rbf_tests`
- [ ] `bng_regtest_init_tests`
- [ ] `txdownload_tests`
- [ ] `txindex_tests`
- [ ] `txpackage_tests`
- [ ] `txvalidation_tests`
- [ ] `txvalidationcache_tests`
- [ ] `validation_chainstate_tests`
- [ ] `validation_chainstatemanager_tests`
- [ ] `spend_tests`
- [ ] `wallet_tests`

## functional-python-tests (`./run-all-tests.sh functional-python-tests`)

Root cause: BNG renamed the regtest bech32 hrp to `bngr`, but
`test_framework/address.py`'s `create_deterministic_address_bcrt1_p2tr_op_true()`
still hardcodes upstream's `bcrt1`, breaking the shared chain-cache bootstrap
(`_initialize_chain()` and `create_cache.py`) with `Error: Invalid address (-5)`. See
[doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/fixes/functional.md](doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/fixes/functional.md).

- [ ] Any functional test with `setup_clean_chain = False` (the default) that hasn't
      already got a cached chain built before this regressed — essentially all of
      `BASE_SCRIPTS` in `test/functional/test_runner.py`.
- [ ] `test_runner.py` invocations with 2+ scripts and default parallel jobs (triggers
      the same bug via `create_cache.py`'s upfront cache-population path).
