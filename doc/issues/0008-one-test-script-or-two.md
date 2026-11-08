# 0008 — One script to run the tests, or two

Status: blocked on a decision by the user
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: `run-all-tests.sh`, [`../gip/GIP-0003-mem-hard-ctam1/tests/README.md`](../gip/GIP-0003-mem-hard-ctam1/tests/README.md) (`tools/run.sh`)

`run-all-tests.sh` starts the server through
`test/ctam/ctam_server_bootstrap.py`, and so does `tests/tools/run.sh`, which
adds the recording: a results table per run and statistics against the
previous run.

## Decision needed

One script for everything, or `run-all-tests.sh` for people and
`tests/tools/run.sh` for the record?

## Done when

The answer is in the code: the two merged, or each documented for its use.
