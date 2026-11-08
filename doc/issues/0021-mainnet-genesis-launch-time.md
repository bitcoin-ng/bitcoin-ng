# 0021 — Set mainnet's genesis time to the launch time

Status: backlog
GIP: [GIP-0006 Pre-Genesis Checks](../gip/GIP-0006-pre-genesis-checks/README.md)
Related: `src/kernel/chainparams.cpp`

Mainnet's genesis carries a placeholder time, `genesis.nTime = 1769169600`.
Set it to the actual launch time of BNG mainnet. The genesis must then be mined
again for the CTA-SHA256 identity, and its header updated in
`GENESIS_HEADERS` in `test/ctam/ctam_server_bootstrap.py`.

## Done when

Mainnet's genesis time is the launch time, and the node and the bootstrap
agree on its header and `hashGenesisBlock`.
