# cpp unit test suite: known bugs found while landing CTAM daemon provisioning

Bug record, 2026-07-20. Found while verifying
[shared-ctam-daemon-provisioning.md](shared-ctam-daemon-provisioning.md) end to end
via `./run-all-tests.sh cpp-unit-tests`; unrelated to daemon connectivity/lifecycle
and **not fixed** as part of that work — tracked here and in the repo-root
[broken_tests.md](../header-change-playbook-aka-broken-tests.md) checklist so it isn't
re-discovered/re-diagnosed from scratch.

## Stale hardcoded chain-tip hash in `TestChain100Setup`

**Status: FIXED 2026-07-20.** `src/test/util/setup_common.cpp:404` updated
`b1f24428…` → `49bce52f2f6c97030bfc782606f987c6530c19f94719ed752fb6f60baf2febaf`
(the deterministic tip of the CTAM-mined 100-block chain, captured directly and
confirmed identical across three suites and fresh daemon processes). See also the
sibling assumeutxo fix below, which was needed for the two `validation_chainstate*`
suites in the same list.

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
against a hardcoded constant. [harden-ctam-mining.md](../../rationale/2026-07-19-ctam-mandatory.md)
removed the stateless SHA256d fallback so this fixture now mines exclusively through
CTAM — which changes what ends up in the mined header/block content relative to
whatever produced the original hardcoded hash. The hash was most likely never
recomputed/updated for the CTAM-mined chain when that change landed.

### Fix applied

Confirmed the CTAM-mined 100-block chain is consensus-valid (it reaches height 100,
i.e. every block was accepted by CTAM-backed validation) and the tip hash is
deterministic (identical across `blockchain_tests`, `wallet_tests`, `spend_tests` and
fresh daemon processes — CTAM mining scans nonces from 0, and CTA-SHA256 is a pure
function of the header work bytes). Updated the hardcoded constant at
`setup_common.cpp:404` to `49bce52f…`. No other copy of that exact constant exists
(`grep` for the old hash returned only this one site).

## Stale hardcoded regtest assumeutxo `blockhash` (height 110)

**Status: FIXED 2026-07-20.**

Fixing the tip-hash assert left 2 of the 18 still failing —
`validation_chainstate_tests` and `validation_chainstatemanager_tests` — but with a
*different* symptom: `CreateAndActivateUTXOSnapshot(...)` failed, because
`ChainstateManager::ActivateSnapshot` looks up the snapshot's base block in the
hardcoded regtest `m_assumeutxo_data` table
([`src/kernel/chainparams.cpp`](../../../../../../src/kernel/chainparams.cpp)) *by
blockhash*, and the height-110 entry's `blockhash` was still Bitcoin Core's
(`ade1b170…`). On the CTAM-mined chain the height-110 block hash is `4cd33950…`, so
the lookup missed.

Captured the real snapshot values by printing `CreateUTXOSnapshot`'s result from the
test helper. Notably the `txoutset_hash` (`b952555c…`) and `nchaintx` (111) were
**unchanged** — the UTXO set at height 110 is content-identical (same 110 coinbase
outputs to the same key), only the block that anchors it differs. So only `blockhash`
was updated (`ade1b170…` → `4cd33950…`); `hash_serialized` and `m_chain_tx_count`
stay as-is.

The height-200 (fuzz target `utxo_snapshot.cpp`) and height-299
(`feature_assumeutxo.py`) entries in the same table are also Core-era values and will
likewise be stale for the CTAM chain, but neither is exercised by the cpp-unit-tests
ctest run, so they are out of scope here (height 299 belongs with the functional-test
work, which is blocked on the separate bech32-hrp bug — see
[functional.md](functional.md)).

## Open: `wallet_tests` CTAM timeout flake

Not a stale-hash issue and not fully resolved. With both fixes above in place,
`wallet_tests` passes standalone but intermittently fails in the full `ctest` run
~90s in with `CtamRestError: Could not connect to CTAM REST service at
127.0.0.1:8080 (timeout reached)` — a single REST call exceeding the 5s
`-ctamtimeoutms` default near the tail of the ~7-min run, i.e. the shared daemon (or
the machine) stalling under sustained load rather than any test-logic error.
Candidate fixes: raise the CTAM client timeout for the cpp test run (globally via
`DEFAULT_CTAM_TIMEOUT_MS`, or just for tests), or treat it as an environmental flake.
See the repo-root [broken_tests.md](../header-change-playbook-aka-broken-tests.md).
