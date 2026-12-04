# 0030 — Port or delete the large CTAM tests written for the archive server

Status: backlog
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [issue 0002](archive/0002-port-archive-ctam-tests.md),
[the node and the CTAM server](../gip/GIP-0003-mem-hard-ctam1/architecture/node-and-server.md),
[`../gip/GIP-0003-mem-hard-ctam1/tests/causes.md`](../gip/GIP-0003-mem-hard-ctam1/tests/causes.md) (`archive-tests`)

Six tests written against the archive server are too large to port in
passing. Each checks several properties of the trunk, its branches and
rewinds, and calls helpers and routes that are gone (`ctam_status`,
`test_framework.ctam_trunk_identity`, `trunk_hash`, `keep_branch`,
`/branches`). Counted on 2026-11-08 as lines, and uses of a removed name:

| Test | Lines | Removed names used |
| --- | ---: | ---: |
| `ctam_chained_trunk_hash.py` | 523 | 79 |
| `ctam_restart_coordination.py` | 483 | 31 |
| `ctam_mining_flows.py` | 474 | 9 |
| `feature_dual_pow.py` (extended, not in the default run) | 393 | 11 |
| `interface_ctam_rest_mining.py` | 311 | 15 |
| `ctam_node_isolation.py` | 296 | 42 |

## What survives, test by test

Analysed 2026-11-08. Every one of the six imports
`test_framework.ctam_trunk_identity`, which is gone, so each fails at import.

- **`ctam_restart_coordination.py`**: nearly all of it survives. Its restart,
  kill and wipe cases map to `/blocks`, the context route and the node's
  startup log; the case of a server ahead after `invalidateblock` expects a
  rewind the 1.0 server never makes, and is rewritten. About a day.
- **`ctam_node_isolation.py`**: the per-node genesis, mining and sync checks
  survive; the `cta_sha256` probes and retained branches go with the trunk;
  the fork "pivot" becomes "both tips stay connected". Waits on question 9 of
  [issue 0032](0032-test-questions-for-the-user.md).
- **`ctam_mining_flows.py`**: survives on the bootstrap's helpers instead of
  its own client, which checks the wrong `/health` field, lacks an `import
  time`, and shadows the framework's `ctam_url`. Its fast-forward data is in
  the old header layout and is regenerated.
- **`ctam_chained_trunk_hash.py`**: mostly the trunk's. What survives, the
  network identity and its inputs and the ids reproduced by
  `-ctamverifychain`, is about 80 lines; its pinned regtest S0 `c5a1b4…`
  is not what `compute_ctam_s0()` gives today (`d0b3eb32…`). Those 80 lines
  are ported under [issue 0033](0033-state-identity-and-recompute.md), with
  the identity's rename; what is left here is deleting the rest.
- **`interface_ctam_rest_mining.py`**: tests the server's contract with no
  node. Waits on question 10.
- **`feature_dual_pow.py`**: done 2026-11-18, rewritten at 1008-block
  boundaries on the framework's own server; see question 11 of
  [issue 0032](0032-test-questions-for-the-user.md).

Helpers the ports share, to add to the framework: whether a server holds a
block (the context route), a server's tips (`/blocks`), and a gray-box reader
of a server's state directory (`meta.json` per block, `branches.json`, the
`S/` segment files).

## Steps

1. For each test, list the properties it checks.
2. Ask the user which of them hold under the CTAM server 1.0. A property that
   existed only because of the trunk goes with the trunk.
3. Rewrite the test against the seven routes, reading state gray-box, or
   delete it with the reason recorded here.

## Done when

None of the six tests fails for a name or route that no longer exists.
