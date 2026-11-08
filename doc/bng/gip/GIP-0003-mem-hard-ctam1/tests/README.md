# Tests on the CTAM server 1.0

How much of BNG's test base works against the CTAM server 1.0, how much does
not, and why. The two suites are run and counted separately: the C++ unit
suites under ctest, and the Python functional suite under `test_runner.py`.
This directory is the evidence for the loop in
[`../api-update-and-consensus-sync.md`](../api-update-and-consensus-sync.md).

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
doc/bng/gip/GIP-0003-mem-hard-ctam1/tests/tools/run.sh unit
doc/bng/gip/GIP-0003-mem-hard-ctam1/tests/tools/run.sh functional -j 6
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

## Where things stand

| Suite | Latest run | Pass | Of |
| --- | --- | ---: | ---: |
| unit | [2026-11-08 19:10](reports/2026-11-08-1910-unit.md) | 159, 1 skipped | 160 |
| functional | a run on the fixed tree is going | | 284 |
