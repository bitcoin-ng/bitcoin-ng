# Tests on the CTAM server 1.0

How much of BNG's test base works against the CTAM server 1.0, how much does
not, and why. The two suites are run and counted separately: the C++ unit
suites under ctest, and the Python functional suite under `test_runner.py`.
Open work found here becomes a card on
[`doc/issues/`](../../../issues/kanban.yaml).

| File | Holds |
| --- | --- |
| [`unit-tests.md`](unit-tests.md) | every unit suite by theme, with the latest run's status, class and signature |
| [`functional-tests.md`](functional-tests.md) | every functional test the same way |
| [`error-classes.md`](error-classes.md) | the classes a failure is sorted into, and the cost scale |
| [`causes.md`](causes.md) | one entry per root cause: class, cost, tests held back, state |
| [`ledger.tsv`](ledger.tsv) | hand classification of tests the rules leave `UNKNOWN` |
| [`reports/`](reports/README.md) | one report per run, and each run's table in `reports/data/` |
| `tools/run.sh` | runs one suite and writes its table |
| `tools/overview.py` | turns a run into tables and statistics |

## Running

From the BNG checkout, with ctam beside it as `../../ctam` (or
`CTAM_REPO_ROOT`), both built:

```sh
(cd ../../ctam && cargo build --release)
cmake --build build_all_test -j10
doc/gip/GIP-0003-mem-hard-ctam1/tests/tools/run.sh unit
doc/gip/GIP-0003-mem-hard-ctam1/tests/tools/run.sh functional -j 8
```

`run.sh unit` starts one ctam server on port 8080 through
`test/ctam/ctam_server_bootstrap.py` and runs ctest serially against it.
`run.sh functional` lets the framework start one server per node. Arguments
after `functional` go to `test_runner.py`, so one test can be run alone. Each
run prints its statistics against the previous run of the same suite.

Then write the run's report, and refresh the overview page from the run's
table:

```sh
tools/overview.py table reports/data/<run>-unit.tsv
tools/overview.py stats reports/data/<run>-unit.tsv --previous reports/data/<older>-unit.tsv
```

## The loop

1. Rebuild both: `cargo build --release` in ctam, `cmake --build build_all_test` here.
2. `tools/run.sh unit`, then `tools/run.sh functional -j 8`.
3. Write the run's report in `reports/`, in the format of its README.
4. Classify every failure ([error classes](error-classes.md)), name its root cause in
   [`causes.md`](causes.md), and price it in `ledger.tsv`.
5. Fix the cheapest open cause, or the one that blocks the most tests, and go to 1.

Run both suites whenever the node follows a new ctam commit: nothing else tells the node that
the server's contract moved.

The functional suite runs every test in parallel except those in `SEQUENTIAL_SCRIPTS` in
`test/functional/test_runner.py`, which run alone. Unit fixes are iterated in a second
build directory, `build_iter`, so a functional run's binaries are never rebuilt under it.

## Where things stand

| Suite | Latest run | Pass | Of |
| --- | --- | ---: | ---: |
| unit | [2026-11-08 22:26](reports/2026-11-08-2226-unit.md) | 159, 1 skipped | 160 |
| functional | [2026-12-04 13:49](reports/2026-12-04-1349-functional.md) | 248, 23 skipped | 284 |
