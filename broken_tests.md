# Broken tests

TODO checklist of currently-broken tests, so they're tracked in one place instead of
being re-discovered from scratch each time someone runs the suite. Check an item off
once it passes again in a plain `./run-all-tests.sh` run; if the fix changes the
root cause analysis, update the linked doc too.

## Current state (2026-07-20, paused)

- **cpp-unit-tests**: both stale-hash root causes **fixed** (`TestChain100Setup` tip
  hash + height-110 assumeutxo `blockhash`). Last full `ctest` run: `157/158` passing.
  The 17 formerly-failing suites confirmed green; the 18th, `wallet_tests`, passes
  standalone but hit a one-off CTAM **timeout** near the tail of the full run (details
  below). Source fixes are done and built; not yet re-verified in a clean full run.
- **wallet_tests timeout**: decision deferred, and it may not be a mere load flake —
  see the difficulty-growth hypothesis below (possible real bug, needs inspection). Do
  NOT burn ~7 min re-running the full suite to chase it right now (paused per request).
- **functional-python-tests**: **not started** — still blocked on the bech32-hrp bug.

**Next step when resuming**: decide how to handle the `wallet_tests` timeout (raise
`-ctamtimeoutms` for tests only, raise the global default, or treat as flake), then do
one clean full `./run-all-tests.sh cpp-unit-tests` to confirm 158/158. After that,
tackle the functional-python-tests hrp bug.

## cpp-unit-tests (`ctest`, via `./run-all-tests.sh cpp-unit-tests`)

**Fixed 2026-07-20.** Two stale hardcoded values that no longer matched the
CTAM-mined chain (BNG headers carry extra CTAM work fields and PoW is the custom
CTA-SHA256 digest from the CTAM daemon, not SHA256d — so both block hashes and the
winning nonces differ from Bitcoin Core's). Both recomputed against the deterministic
CTAM-mined chain. See
[doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/fixes/cpp-unit-tests.md](doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/fixes/cpp-unit-tests.md).

- `TestChain100Setup` tip-hash assert (`src/test/util/setup_common.cpp`): 16 suites
  below.
- Height-110 regtest assumeutxo `blockhash` (`src/kernel/chainparams.cpp`): the 2
  `validation_chainstate*` suites (`hash_serialized`/`m_chain_tx_count` unchanged —
  the UTXO set is content-identical).

- [x] `blockchain_tests`
- [x] `blockfilter_index_tests`
- [x] `blockmanager_tests`
- [x] `coinstatsindex_tests`
- [x] `disconnected_transactions`
- [x] `interfaces_tests`
- [x] `miniminer_tests`
- [x] `rbf_tests`
- [x] `bng_regtest_init_tests`
- [x] `txdownload_tests`
- [x] `txindex_tests`
- [x] `txpackage_tests`
- [x] `txvalidation_tests`
- [x] `txvalidationcache_tests`
- [x] `validation_chainstate_tests`
- [x] `validation_chainstatemanager_tests`
- [x] `spend_tests`
- [x] `wallet_tests` (passes standalone; see timeout flake note below)

### Open: `wallet_tests` CTAM timeout — needs inspection, possibly a real bug

Not a stale-hash issue — the root cause above is fixed and `wallet_tests` passes
standalone. In the full `ctest` run it fails ~90s in with
`CtamRestError: Could not connect to CTAM REST service at 127.0.0.1:8080 (timeout
reached)`: a REST call exceeding the 5s `-ctamtimeoutms` default, near the tail of the
~7-min run.

**Hypothesis to check first (may be a real bug, not just load):** a CTAM request only
gets slow enough to blow a 5s timeout if the daemon had to operate on a **larger
context** — i.e. the CTAM context size / difficulty *grew* during the run. But basic
Core-derived cpp unit tests are supposed to run on **frozen** regtest difficulty
(`fPowNoRetargeting = true`, ctx pinned at the default 27; memory/energy retargeting
is only supposed to happen behind the `-test=powretargeting` opt-in — see
[pow-retarget-diff-tests.md](doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/pow-retarget-diff-tests.md)).
If something in `wallet_tests` (or state accumulated across the shared cpp daemon over
the full run) is driving a context resize to a bigger size, CTA-SHA256 gets
proportionally slower and eventually times out — and that resize itself would be the
bug, not the timeout. So before treating this as load:
1. Check whether the CTAM daemon's context size is still 27 when `wallet_tests` runs
   in the full suite, or whether it grew (daemon `/status`, or CTAM debug logging).
2. If it grew, find what triggered the retarget/resize on a suite that should be
   frozen — that's the real defect to fix (a load/timeout bump would just mask it).
3. Only if the context stays at 27 is this genuinely a load flake; then the candidate
   fixes are raising `-ctamtimeoutms` for the cpp test run, or accepting it as
   environmental.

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
