# 0002 — Port the CTAM functional tests written for the archive server

Status: todo
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [the node and the CTAM server](../gip/GIP-0003-mem-hard-ctam1/architecture/node-and-server.md),
[`../gip/GIP-0003-mem-hard-ctam1/tests/causes.md`](../gip/GIP-0003-mem-hard-ctam1/tests/causes.md) (`archive-tests`)

## The problem

Eight functional tests were written against the archive server, with its
trunk, branches, rewinds and status fields. They call helpers and routes that
are gone (`ctam_status`, `test_framework.ctam_trunk_identity`, `trunk_hash`,
`keep_branch`, `/branches`), so they fail at their first CTAM call. Counted on
2026-11-08 as lines, and uses of a removed name:

| Test | Lines | Removed names used |
| --- | ---: | ---: |
| `ctam_chained_trunk_hash.py` | 523 | 79 |
| `ctam_node_isolation.py` | 296 | 42 |
| `ctam_restart_coordination.py` | 483 | 31 |
| `ctam_cross_node_trunk_identity.py` | 143 | 15 |
| `interface_ctam_rest_mining.py` | 311 | 15 |
| `ctam_reindex_state_identity.py` | 118 | 13 |
| `feature_dual_pow.py` | 393 | 11 |
| `ctam_mining_flows.py` | 474 | 9 |

`mining_mainnet.py` belongs here too: it replays a 2016-block alternate
mainnet chain (`data/mainnet_alt.json`) mined against Bitcoin's genesis, with
Bitcoin's `0x1d00ffff` difficulty and 2016-block retarget. BNG's mainnet has a
new genesis, `powLimit` `0x1f00ffff`, a 1008-block epoch and two dials. The
test needs a BNG scenario, not regenerated data.

## Steps

For each test: decide what property it establishes under the CTAM server 1.0
([the node and the CTAM server](../gip/GIP-0003-mem-hard-ctam1/architecture/node-and-server.md)), then
rewrite it against the seven routes, or delete it with the reason recorded
here. A property that existed only because of the trunk goes with the trunk.

## Done when

None of the eight tests, or `mining_mainnet.py`, fails for a name or route
that no longer exists.
