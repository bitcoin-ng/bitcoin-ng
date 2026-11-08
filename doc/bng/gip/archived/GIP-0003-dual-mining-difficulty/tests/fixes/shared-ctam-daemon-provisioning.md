# Shared CTAM daemon provisioning for the functional test suite

Fix record, 2026-07-20. Resolves open questions 5 ("Multi-node functional tests") and
6 ("Per-test daemon hygiene") in
[pow-retarget-diff-tests.md §7](../history.md#7-open-questions--resolutions),
and is the test-infrastructure cost accepted in
[harden-ctam-mining.md](../../rationale/2026-07-19-ctam-mandatory.md#cost-accepted). See also
[functional.md](functional.md) and [cpp-unit-tests.md](cpp-unit-tests.md) for related,
still-open bugs found while landing this.

## Problem

`harden-ctam-mining.md` made CTAM PoW enforcement non-optional: every RPC
block-generation path (`generatetoaddress`, `generateblock`, the shared 199-block
regtest chain cache built by `test_framework.py:_initialize_chain()`, ...) now
unconditionally requires a live, reachable CTAM REST daemon. But only two of the
~180 functional test scripts ever provisioned one for themselves
(`ctam_mining_flows.py`, `interface_ctam_rest_mining.py`, both self-managed). Every
other test — anything using the default `setup_clean_chain = False`, which triggers
the shared chain-cache bootstrap — failed immediately with:

```
test_framework.authproxy.JSONRPCException: CTAM status is missing bng_height; cannot
prove trunk state matches BNG chain prefix (-32603)
```

or, once nothing was listening at all:

```
test_framework.authproxy.JSONRPCException: Could not connect to CTAM REST service at
127.0.0.1:8080 (unknown) (-32603)
```

Separately, `run-all-tests.sh`'s own `run_functional_tests` step was broken: it looked
for the built `test_runner.py` under a hardcoded `build/` directory that never
existed on this branch (the real build dir is `build_all_test`, configurable via
`TEST_BUILD_DIRS`), and fell back to the *source* `test/functional/test_runner.py`,
which can't locate `test/config.ini` relative to itself. So running functional tests
via the script failed before even reaching the CTAM problem above.

## Fix

**Shared bootstrap module**: [`test/ctam/ctam_server_bootstrap.py`](../../../../../../test/ctam/ctam_server_bootstrap.py)
is the single place that knows how to find the sibling `ctam` repo, build it once via
`cargo build` if needed, spawn a REST-serving instance on a given host/port, wait for
it to become healthy, and tear it down (`find_ctam_repo`, `check_ctam_available`,
`ensure_ctam_binary`, `start_ctam_server`, `CtamServer.stop`). It also runs directly as
a CLI (`python3 test/ctam/ctam_server_bootstrap.py --port 8080`) to start a daemon for
manual/local use.

**Per-node auto-provisioning by default**: `BitcoinTestFramework`
([`test_framework.py`](../../../../../../test/functional/test_framework/test_framework.py))
gained `self.ctam_auto_provision = True` (set `False` in `set_test_params()` to opt a
test out) and `_provision_ctam_server(node_index)` (`test_framework.py:521`), called
from `add_nodes()` (`test_framework.py:586-590`) and from the shared chain-cache
bootstrap in `_initialize_chain()` (`test_framework.py:936-945`, the code path that
was silently starving of CTAM connectivity before this fix). Each node gets its own
daemon on its own port via the new `ctam_port(n)` helper
([`util.py:403`](../../../../../../test/functional/test_framework/util.py), following
the existing `p2p_port`/`rpc_port`/`tor_port` pattern) — implementing decision 5 in
[pow-retarget-diff-tests.md §1](../history.md#1-decisions-locked-in-so-far):
one CTAM daemon per node, never shared, so there is no daemon-side commit-ordering
concurrency to design. Spawned daemons are tracked in `self._ctam_servers` and stopped
in `shutdown()` (`test_framework.py:393`), matching the framework's existing
"leave dangling processes on test failure, clean up on success" behavior for nodes.

**Manual override**: setting `CTAM_SERVER_MODE=manual` plus `CTAM_REST_URL=<url>`
(env vars, `test_framework.py:167-168`) skips auto-provisioning entirely and points
every node at one already-running daemon instead — for a developer who started a
daemon by hand (e.g. via the bootstrap CLI above) and wants every node to share it,
same as the pre-fix assumption. This is exposed at the top level via
`run-all-tests.sh --ctam-manual URL` (or the same two env vars directly), per the
requirement that the top-level test script — not just the Python framework — expose
the setting.

**Deduplication**: `ctam_mining_flows.py` and `interface_ctam_rest_mining.py` had
near-identical private copies of the repo-discovery/build/spawn/wait/stop logic; both
now import it from the shared module instead. `ctam_mining_flows.py` is the one
deliberate exception to per-node provisioning — it sets `ctam_auto_provision = False`
and keeps its own single shared daemon across its 3 nodes, because it specifically
tests CTAM reset/replay/commit lifecycle semantics that assume one daemon shared
across those nodes (see the "not yet implemented" note in decision 5, now updated).
Writing a multi-node divergent-mining or reorg test should use the framework's
default per-node provisioning, not `ctam_mining_flows.py`'s pattern.

**`run-all-tests.sh`**: fixed to resolve the functional test runner against the
actual configured build dir; gained a `MODE` argument
(`all` / `cpp-unit-tests` / `functional-python-tests`); folded CTAM cpp coverage into
the `cpp-unit-tests` category. The two previously separate `run-ctam-tests.sh` /
`run-ctam-functional-tests.sh` scripts are deleted; their coverage now lives in the
two standard categories.

**cpp-unit-tests category, corrected design**: the first version of this fix only
spawned a daemon around the extra `ctam_rest_client_tests -- -ctam=1` invocation,
on the (wrong) assumption that plain `ctest` coverage didn't need one. In fact almost
every `TestingSetup`-derived unit test mines through CTAM now (`blockchain_tests`,
`wallet_tests`, `validation_*`, ... — the same force-CTAM change described in
[harden-ctam-mining.md](../../rationale/2026-07-19-ctam-mandatory.md)), and `ctest`'s generated
`add_test()` commands have fixed args with no way to inject a per-test
`-ctamresturl` — so those 45+ suites failed with
`CtamRestError: Could not connect to CTAM REST service at 127.0.0.1:8080` the moment
a user actually ran `run-all-tests.sh cpp-unit-tests` with no daemon of their own
already listening. Corrected in `run_cpp_unit_tests()` (`run-all-tests.sh`):
`start_cpp_ctam_daemon` now starts **one** daemon at the default `-ctamresturl`
(`127.0.0.1:8080`, via `ctam_server_bootstrap.py --background`) before `ctest` runs
for any `TEST_BUILD_DIRS` entry, `stop_cpp_ctam_daemon` tears it down after — since
ctest invokes `test_bitcoin` sequentially (no `-j`), one daemon safely serves every
suite in turn.

**`ctam_rest_client_tests`'s `-ctam` opt-in flag removed entirely**: this suite used
to require an explicit `-- -ctam=1` to do anything at all — every test case started
with `if (!CTAMTestsEnabled()) { BOOST_TEST_MESSAGE("skipping..."); return; }`
([`src/test/bng/ctam_rest_client_tests.cpp`](../../../../../../src/test/bng/ctam_rest_client_tests.cpp)),
`CTAMTestsEnabled()` was `gArgs.GetBoolArg("-ctam", false)`, the flag was registered
in `SetupCommonTestArgs()`
([`src/test/util/setup_common.cpp`](../../../../../../src/test/util/setup_common.cpp)),
and `add_boost_test()`
([`src/test/CMakeLists.txt`](../../../../../../src/test/CMakeLists.txt)) special-cased
this one suite's `add_test()` command to pass `-ctam=1`, with a matching
`"skipping ctam_rest_client_tests"` entry in `SKIP_REGULAR_EXPRESSION` so ctest
reported the no-op as `Skipped` rather than a real result. That flag predates this
fix and made sense when a daemon was only sometimes available; now that one is
*always* guaranteed to be running for the whole `ctest` pass (previous paragraph),
the opt-in check is dead weight the suite doesn't need any more than
`blockchain_tests` or `wallet_tests` need one — CTAM REST is simply always in use.
All of it is removed: the `CTAMTestsEnabled()` guard in every test case, the
`-ctam` arg registration, the `SKIP_REGULAR_EXPRESSION` entry, and the special-cased
`add_test()` branch — `ctam_rest_client_tests` is now registered with the exact same
generic `add_test()` call as every other suite, no special-casing anywhere, and
just runs for real as part of the normal `ctest` pass (confirmed: `41/158 Test #41:
ctam_rest_client_tests ... Passed`).

The `--background` CLI mode was added to `ctam_server_bootstrap.py` for this: start,
block until healthy, print `PID=.. URL=.. STATE_DIR=.. LOG=..`, and return
immediately, leaving the daemon running as a detached child process for the shell
script to `kill` and `rm -rf` later. This also required switching `CtamServer`'s
state directory from a `tempfile.TemporaryDirectory` object to a plain
`tempfile.mkdtemp()` path with explicit `shutil.rmtree` in `stop()` — the
`TemporaryDirectory` object's GC-triggered cleanup would otherwise delete the state
directory out from under the still-running daemon the moment the short-lived
`--background` CLI process exits.

## Verification

Ran directly (not just compiled) against `build_all_test`:

- `interface_ctam_rest_mining.py` — passed (self-managed, no framework provisioning).
- `ctam_mining_flows.py` — passed (self-managed, shared 3-node daemon, unchanged
  behavior after deduplication).
- `example_test.py` under default auto mode — got past chain-cache bootstrap and node
  startup with no CTAM error at all (previously failed there every time); the run's
  eventual failure is the unrelated p2p-loopback issue in this sandboxed dev
  environment, not CTAM.
- `example_test.py` under `CTAM_SERVER_MODE=manual` against a daemon started via
  `ctam_server_bootstrap.py`'s CLI — confirmed no new daemon was auto-spawned, the
  manual one was reused, matching the intended override behavior.
- `./run-all-tests.sh cpp-unit-tests` end to end, auto mode, no daemon running
  beforehand: went from `72% tests passed, 45 tests failed` (pre-fix, all connection
  errors) to `89% tests passed, 18 tests failed` (post-fix, `ctam_rest_client_tests`
  no longer in the Skipped or FAILED list at all — it now passes as part of the
  normal ctest pass). The remaining 18 are a single, different, pre-existing root
  cause unrelated to daemon connectivity — see [cpp-unit-tests.md](cpp-unit-tests.md)
  and the repo-root [broken_tests.md](../header-change-playbook-aka-broken-tests.md) checklist.
- `--background` mode manually: confirmed the daemon survives the CLI process exiting
  (state dir intact, process reachable and killable by the printed PID), and that
  `curl`ing its `/health` endpoint works while it runs detached.

## Cost

Every functional test that reaches chain-cache bootstrap now needs the sibling `ctam`
repo, a Rust toolchain (`cargo`) or a pre-built binary, and pays a one-time
`cargo build` cost (the built binary is then reused — the 199-block chain cache
itself is also only built once per `--cachedir`, so this is a one-time cost per
machine/cache, not per test run).
