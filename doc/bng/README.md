
# Bitcoin Next-Generation

*bitcoin-ng* is a modification of the bitcoin core to make mining memory-hard process (instead of energy hard).

The name of the project is *Bitcoin Next-Generation* (BNG) to reflect the changes made to the original bitcoin protocol. Sometimes we refer to it as *bitcoin-ng* or even shorter - *generation* blockchain.

## Branches and Versions

Initial fork comes from v30.0 of the btc-core. The original is referenced as [upstream](https://github.com/bitcoin/bitcoin).

All BNG related branches are prefixed with `bng/`. Hence, main project branch is `bng/main`. Without the prefix it is identical to the upstream bitcoin core.

Initial *generation* release version is `v0.1.0` following semantic versioning scheme. It is prepared under the `bng/v0.1.x` branch. It will accumulate only bug fixes. The same goes for future releases with fixed major / minor in version tuple.

## Improvement Proposals

Changes proposed by BNG are tracked as [Generation Improvement Proposals (GIPs)](gip/README.md).

[**GIP-0003 — dual mining difficulty**](gip/GIP-0003-dual-mining-difficulty/README.md) is
the largest of them and the one currently in flight. Start with its README: the *cascade* section
explains why making one difficulty dial movable ended up rewriting block identity, chain selection,
the header format and the CTAM orchestration layer. Its open work is in one place,
[`STATUS.md`](gip/GIP-0003-dual-mining-difficulty/STATUS.md); what landed is in
[`ChangeLog.md`](gip/GIP-0003-dual-mining-difficulty/ChangeLog.md).

## Consensus

[`consensus-rules.md`](consensus-rules.md) — which consensus operations require a
lock and which do not, on both the BNG node and the CTAM daemon, plus a complete
inventory of every lock in the picture and why it exists.

[`diagrams/lock-analysis/`](diagrams/lock-analysis/README.md) — the `cs_main`
census behind it: per-file classification, ranked lock-scope openers, call trees
from a `headers` message down to the blocking socket, and the scripts to
reproduce all of it.
