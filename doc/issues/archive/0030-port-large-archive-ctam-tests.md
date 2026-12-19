# 0030 — Port or delete the large CTAM tests written for the archive server

Status: done
GIP: [GIP-0003 on the CTAM server 1.0](../../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [issue 0002](0002-port-archive-ctam-tests.md),
[the node and the CTAM server](../../gip/GIP-0003-mem-hard-ctam1/architecture/node-and-server.md),
[`../../gip/GIP-0003-mem-hard-ctam1/tests/causes.md`](../../gip/GIP-0003-mem-hard-ctam1/tests/causes.md) (`archive-tests`),
questions 8 to 11 of [issue 0032](../0032-test-questions-for-the-user.md)

Six tests written against the archive server failed at import, on
`test_framework.ctam_trunk_identity`, and called helpers and routes that are
gone (`ctam_status`, `trunk_hash`, `keep_branch`, `/branches`).

## What the tests asked, and what replaces it

Every one of them asked whether the server's position matched the node's tip.
The CTAM server 1.0 has no position: it keeps every block it connected and
writes each to its store. What is left to test between the two processes is
which blocks the server holds, and whether the node connects the ones it
lacks. Only `ctam_restart_coordination.py` had that subject, so it was
rewritten and the others deleted.

| Test | Outcome |
| --- | --- |
| `ctam_restart_coordination.py` | rewritten as `ctam_server_store.py`, with `ctam_server_restart.py` folded in |
| `ctam_chained_trunk_hash.py` | deleted; the identity and its inputs are ported under [issue 0033](../0033-state-identity-and-recompute.md), and the replay is `ctam_verifychain.py` |
| `ctam_node_isolation.py` | deleted; nodes may share a server (question 9), and the `cta_sha256` probes, retained branches and producer barrier have no counterpart |
| `ctam_mining_flows.py` | deleted; a client-side fast-forward is now `submitblock`, and its case of a miner with no server moved to `ctam_server_store.py` |
| `interface_ctam_rest_mining.py` | deleted; the server's contract is tested in ctam (`tests/api.rs`, `tests/concurrency.rs`), question 10 |
| `feature_dual_pow.py` | rewritten 2026-11-18 at 1008-block boundaries, question 11 |

## `ctam_server_store.py`

One node at an epoch of 12 blocks, so the store holds base-state dumps as
well as block deltas. Each case ends with the server holding the node's
active chain, and the node's starts are held to the number of blocks they
connect:

- the server restarts on its store, is killed, or comes back on an empty
  store, each under a running node that then mines;
- the node restarts on a server that holds its chain (0 blocks), and on an
  older copy of the store (the 30 blocks mined since);
- the node leaves three blocks for a fork: the server keeps both branches
  across a node restart, and going back to the longer one connects nothing;
- the node refuses to start with no server, and cannot mine while it is down;
- the node is killed; both restart three times over;
- a store with a block removed from the middle is refused by the server, which
  names the folder, and an empty store gets the chain back from the node.

## Found on the way

- **Mining did not connect a missing lineage.** After the server lost its
  store under a running node, `generate` failed with `parent-not-connected`
  until the node restarted; only verification made the repair. Fixed:
  `CtamMiningBackend::SolveHeader` on the active tip connects the tip's
  lineage and searches again.
- **A server ahead of the node costs a start the whole chain.** Filed as
  [issue 0035](../0035-startup-connect-when-server-is-ahead.md).

## Done when

None of the six tests fails for a name or route that no longer exists.
