# cpp unit test suite: known bugs found while landing CTAM daemon provisioning

Bug record, 2026-07-20. Found while verifying
[shared-ctam-daemon-provisioning.md](shared-ctam-daemon-provisioning.md) end to end
via `./run-all-tests.sh cpp-unit-tests`; unrelated to daemon connectivity/lifecycle
and **not fixed** as part of that work — tracked here and in the repo-root
[broken_tests.md](../../../../../../broken_tests.md) checklist so it isn't
re-discovered/re-diagnosed from scratch.

## Stale hardcoded chain-tip hash in `TestChain100Setup`

**Status: open, not fixed.**

Once the CTAM daemon connectivity gap was closed (every `ctest`-invoked
`test_bitcoin` process can now actually reach a live daemon at the default
`-ctamresturl`), 18 previously-hidden failures surfaced, all from the exact same
assertion:

```
Assertion failed: (m_node.chainman->ActiveChain().Tip()->GetBlockHash().ToString() ==
"b1f24428a3db08baa64fb791ccc991d8e167975e05cfbfad8d18a5b98426fb92"), function
TestChain100Setup, file setup_common.cpp, line 404.
```

at [`src/test/util/setup_common.cpp:403-404`](../../../../../../src/test/util/setup_common.cpp).
Confirmed **not** a daemon-state-leak-between-tests issue: killing the daemon,
deleting its state dir, and starting a completely fresh one still reproduces the
identical assertion on the very first test run against it (verified directly with
`blockchain_tests`). So this is a genuine, deterministic mismatch, not test
cross-contamination.

### Affected suites (18, all same root cause)

`blockchain_tests`, `blockfilter_index_tests`, `blockmanager_tests`,
`coinstatsindex_tests`, `disconnected_transactions`, `interfaces_tests`,
`miniminer_tests`, `rbf_tests`, `bng_regtest_init_tests`, `txdownload_tests`,
`txindex_tests`, `txpackage_tests`, `txvalidation_tests`, `txvalidationcache_tests`,
`validation_chainstate_tests`, `validation_chainstatemanager_tests`, `spend_tests`,
`wallet_tests` — i.e. every suite that pulls in `TestChain100Setup`.

### Likely cause

`TestChain100Setup` mines a fixed 100-block chain and asserts the resulting tip hash
against a hardcoded constant. [harden-ctam-mining.md](../harden-ctam-mining.md)
removed the stateless SHA256d fallback so this fixture now mines exclusively through
CTAM — which changes what ends up in the mined header/block content relative to
whatever produced the original hardcoded hash. The hash was most likely never
recomputed/updated for the CTAM-mined chain when that change landed.

### Suggested fix (not implemented here)

Confirm the CTAM-mined 100-block chain from `TestChain100Setup` is otherwise correct
(no consensus/mining bug), then update the hardcoded hash at
`setup_common.cpp:404` to match. Given how many suites assert against this single
constant, double check there isn't a second copy of the same expectation elsewhere
(e.g. `validation_block_tests` or other `TestChain100Setup`-adjacent fixtures) that
also needs updating in lockstep.
