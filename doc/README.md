
# Bitcoin Next-Generation

*bitcoin-ng* is a modification of the bitcoin core to make mining memory-hard process (instead of energy hard).

The name of the project is *Bitcoin Next-Generation* (BNG) to reflect the changes made to the original bitcoin protocol. Sometimes we refer to it as *bitcoin-ng* or even shorter - *generation* blockchain.

## Branches and Versions

Initial fork comes from v30.0 of the btc-core. The original is referenced as [upstream](https://github.com/bitcoin/bitcoin).

All BNG related branches are prefixed with `bng/`. Hence, main project branch is `bng/main`. Without the prefix it is identical to the upstream bitcoin core.

Initial *generation* release version is `v0.1.0` following semantic versioning scheme. It is prepared under the `bng/v0.1.x` branch. It will accumulate only bug fixes. The same goes for future releases with fixed major / minor in version tuple.

## Documentation layout

`doc/` holds BNG's own documentation, laid out as a knowledge base in the
manner of ctam's. Bitcoin Core's documentation, unchanged from v30.0, is in
[`legacy/`](legacy/README.md); the build inputs `CMakeLists.txt`,
`Doxyfile.in`, `README_doxygen.md`, `bitcoin_logo_doxygen.png`,
`README_windows.txt` and `man/` stay here.

| Path | Holds |
| --- | --- |
| [`stack.md`](stack.md) | the languages, tooling and code conventions |
| [`gip/`](gip/README.md) | decisions: the Generation Improvement Proposals, BNG's ADRs |
| [`issues/`](issues/README.md) | open work: the Kanban board, one issue per topic |
| [`memory/`](memory/README.md) | small standing decisions, read at the start of every agent run; local to a checkout, not checked in |
| [`wiki/`](wiki/README.md) | concept cards in hyper-markdown |
| [`status/`](status/README.md) | the audit layer: pages rendered from the board and the GIPs, and the inconsistencies found |
| [`consensus-rules.md`](consensus-rules.md), [`diagrams/`](diagrams/), [`development/`](development/README.md) | analysis and developer notes |
| [`ctam/`](ctam/README.md) | the CTAM server as BNG used it before ctam 1.0 (issue [0018](issues/0018-bng-ctam-docs-to-1.0.md)) |
| [`legacy/`](legacy/README.md) | Bitcoin Core's documentation, building included |

## Improvement Proposals

Changes proposed by BNG are tracked as [Generation Improvement Proposals (GIPs)](gip/README.md).
[GIP-0003](gip/GIP-0003-mem-hard-ctam1/README.md) prices a block in energy and memory and is the
one in flight. What landed is in its [`ChangeLog.md`](gip/GIP-0003-mem-hard-ctam1/ChangeLog.md);
its open work is on the [board](issues/kanban.yaml).

## Consensus

[`consensus-rules.md`](consensus-rules.md) — which consensus operations require a
lock and which do not, on both the BNG node and the CTAM daemon, plus a complete
inventory of every lock in the picture and why it exists.

[`diagrams/lock-analysis/`](diagrams/lock-analysis/README.md) — the `cs_main`
census behind it: per-file classification, ranked lock-scope openers, call trees
from a `headers` message down to the blocking socket, and the scripts to
reproduce all of it.
