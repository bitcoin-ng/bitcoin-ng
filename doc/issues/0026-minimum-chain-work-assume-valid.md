# 0026 — Set `nMinimumChainWork` and `defaultAssumeValid` once mainnet settles

Status: backlog, after mainnet launch
GIP: GIP-0007 Post-Genesis Follow-Ups (reserved in [the GIP index](../gip/README.md))
Related: `src/kernel/chainparams.cpp`

Both are zero on mainnet. Once mainnet has a stable, widely agreed height past
the volatility of launch:

1. Choose a checkpoint block hash at that height.
2. Set `consensus.nMinimumChainWork` to the chainwork at or near it, against
   low-work header and chain denial of service.
3. Set `consensus.defaultAssumeValid` to its hash, so initial block download
   skips script checks before it.

## Done when

Both are set on mainnet to a checkpoint the network agrees on.
