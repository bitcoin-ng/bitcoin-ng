# 0020 — Run the functional suite in parallel by default

Status: done
GIP: [GIP-0003 on the CTAM server 1.0](../../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [0009](../0009-server-footprint-parallel-tests.md), `SEQUENTIAL_SCRIPTS` in `test/functional/test_runner.py`

## What was seen

`test_runner.py` ran only the tests in `PARALLEL_SAFE_SCRIPTS`, about 110
short ones, in parallel and every other test alone, so `-j` had little effect:
about 224 tests sum to about 48 minutes and took about as long in wall time.
The list was justified by the archive server's memory growth
(`committed_branch_stack`), which the CTAM server 1.0 does not have.

Each functional test starts its own CTAM servers, one per node, on ports in
the test's own range, and stops them when it ends; no server is shared between
tests. A server runs one nonce search at a time and answers a second with
`already-mining`, a limit within one server, not across tests. An idle server
holds about 3 MiB, one under `feature_block.py` about 356 MiB.

## Steps

1. Invert the rule: a test runs in parallel unless it is in
   `SEQUENTIAL_SCRIPTS`, each entry with its reason. Start with the tests
   that share one server across their nodes (`ctam_mining_flows.py`,
   `interface_ctam_rest_mining.py`) and the one that grinds on its node's
   server with `bitcoin-util` (`tool_signet_miner.py`).
2. Run the suite with `tools/run.sh functional -j 8` against a ctam built
   from a committed revision; record wall time, peak memory and the
   `already-mining` count.
3. A test that fails only in parallel joins `SEQUENTIAL_SCRIPTS` with its
   reason.

## Done when

The full suite finishes in under about 15 minutes at `-j 8` with no failure
the sequential run did not have, and the run's report is in
`../../gip/GIP-0003-mem-hard-ctam1/tests/reports/`.
