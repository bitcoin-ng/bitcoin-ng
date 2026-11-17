# 0002 — Replace the two `trunk_hash` tests written for the archive server

Status: done
GIP: [GIP-0003 on the CTAM server 1.0](../../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [`../../gip/GIP-0003-mem-hard-ctam1/tests/causes.md`](../../gip/GIP-0003-mem-hard-ctam1/tests/causes.md) (`archive-tests`),
question 6 of [issue 0032](../0032-test-questions-for-the-user.md),
[issue 0030](../0030-port-large-archive-ctam-tests.md) (the large ones),
[issue 0031](../0031-mining-mainnet-bng-scenario.md) (`mining_mainnet.py`)

`ctam_cross_node_trunk_identity.py` and `ctam_reindex_state_identity.py`
checked that the archive server's `trunk_hash` came out the same on two nodes
holding one chain, and after a reindex. The CTAM server 1.0 has no trunk and
no `trunk_hash`; both failed at their first call to a removed helper.

The user's answer to question 6 of issue 0032: drop both, and write two new
tests of what the server keeps.

- `ctam_server_restart.py`: a node mines 20 blocks; the server is restarted
  on its state directory with the node running, and holds every block it
  held, with the same `/blocks`; the node mines 10 more on top.
- `ctam_verifychain.py`: a node mines 20 blocks, then three cycles of a
  restart with `-ctamverifychain`, against the server's own state, against
  a wiped one, and against its own state again. Each cycle waits for the
  node's "re-proved the active chain" line with the chain's height, checks
  every block id, checks that the server holds the chain, and mines 10 more.

## Done when

Both new tests pass, and the old two are gone from the tree and from
`test_runner.py`.
