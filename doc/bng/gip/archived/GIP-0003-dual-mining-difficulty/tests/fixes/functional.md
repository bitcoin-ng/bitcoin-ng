# Functional test suite: known bugs found while landing CTAM daemon provisioning

Bug record, 2026-07-20. Found while verifying
[shared-ctam-daemon-provisioning.md](shared-ctam-daemon-provisioning.md); unrelated to
CTAM and **not fixed** as part of that work — tracked here separately so it isn't
re-discovered/re-diagnosed from scratch.

## Regtest bech32 hrp mismatch breaks the shared chain-cache bootstrap

**Status: FIXED (verified 2026-08-04).** `test/functional/test_framework/address.py` and
`segwit_addr.py` now encode for BNG's regtest `bngr` hrp: `REGTEST_BECH32_HRP` is defined in
`segwit_addr.py` and re-exported, `ADDRESS_BCRT1_*` hold `bngr1…` values, and
`create_deterministic_address_bcrt1_p2tr_op_true()` asserts a `bngr1p…` address. The shared
199-block chain cache builds. The description below is kept as the bug record.

The account of what broke is still accurate as history; do not re-open it from this file. The
live tracker for the functional suite is
[`../functional-suite-tracker.md`](../functional-suite-tracker.md).

---

### Original record

BNG renamed the bech32 human-readable prefix (hrp) per network in
[`src/kernel/chainparams.cpp`](../../../../../../src/kernel/chainparams.cpp):

| Network   | hrp (line)                    | Upstream Core hrp |
|-----------|--------------------------------|--------------------|
| mainnet   | `"bng"` (`chainparams.cpp:216`)  | `"bc"`             |
| testnet3  | `"tbng"` (`chainparams.cpp:312`) | `"tb"`             |
| testnet4  | `"tb"` (`chainparams.cpp:410`, unchanged) | `"tb"`     |
| signet    | `"tb"` (`chainparams.cpp:543`, unchanged) | `"tb"`     |
| regtest   | `"bngr"` (`chainparams.cpp:687`) | `"bcrt"`           |

But [`test/functional/test_framework/address.py:50`](../../../../../../test/functional/test_framework/address.py)'s
`create_deterministic_address_bcrt1_p2tr_op_true()` still hardcodes the upstream
`"bcrt1"` prefix. That helper is used by
`test_framework.py:_initialize_chain()` to mine part of the shared 199-block regtest
chain cache that almost every functional test relies on (any test with the default
`setup_clean_chain = False`).

### Symptom

Once CTAM connectivity itself is fixed (see
[shared-ctam-daemon-provisioning.md](shared-ctam-daemon-provisioning.md)), this
becomes the very next failure for any non-`setup_clean_chain` test, e.g. running
`rpc_misc.py` head-on:

```
test_framework.authproxy.JSONRPCException: Error: Invalid address (-5)
```

thrown from `_initialize_chain()`'s `generatetoaddress()` call, because bitcoind
rejects the `bcrt1...` address as invalid on a chain whose actual hrp is `bngr`.

### Why this matters

This is not a flaky or local issue — it looks like a systemic, repo-wide functional
test breakage: essentially every `BASE_SCRIPTS` test that doesn't set
`setup_clean_chain = True` will hit it the first time it needs the shared chain
cache built (subsequent runs reuse the cached chain directory once it exists, so a
cache built before this regression, or built via a workaround, will mask the bug —
don't take a passing run as proof this is fixed).

### Suggested fix (not implemented here)

Stop hardcoding `"bcrt1"` in `address.py`; derive the expected hrp from the running
chain instead (e.g. thread it through from `test/config.ini` / the chain's own
`bech32_hrp`, or query it via RPC) so the helper tracks whatever `chainparams.cpp`
declares rather than assuming upstream's regtest prefix. Worth grepping
`test/functional/` more broadly for other hardcoded `"bcrt1"`/`"bc1"`/`"tb1"`
literals while fixing this, since the same rename likely affects other helpers beyond
just the p2tr-op-true one.
