# 0001 — A CTAM server per network

Status: todo: `feature_config_args` and `wallet_crosschain` still find no server for their network (run of 2026-11-08 19:11); signet and testnet4 deferred to GIP-0008
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [`../gip/GIP-0003-mem-hard-ctam1/tests/causes.md`](../gip/GIP-0003-mem-hard-ctam1/tests/causes.md) (`unit-server-is-regtest-only`),
[the node and the CTAM server](../gip/GIP-0003-mem-hard-ctam1/architecture/node-and-server.md)

## The problem

A CTAM server holds the chain of one network: it starts from that network's
genesis header, and the node refuses a server whose genesis is not its own
`hashGenesisBlock`. The test harnesses start servers for regtest only:

- The unit harness starts one server, on regtest's genesis, at the default
  `-ctamresturl`, and skips the genesis check for every other chain type
  (`src/test/util/setup_common.cpp`). A suite on mainnet parameters that needs
  the server to hold its chain cannot pass: `miner_tests`.
- The functional framework starts one server per node, always on regtest's
  genesis. A test on another network fails its node's startup:
  `rpc_validateaddress` (main), `tool_signet_miner` (signet), and
  `feature_config_args`, whose node restarts with `-testnet`.

## Steps

1. **The bootstrap starts a server for a named network.** Done.
   `test/ctam/ctam_server_bootstrap.py` keeps a genesis header per network in
   `GENESIS_HEADERS`, `start_ctam_server` and the command line take `chain`,
   and a network without a header raises `CtamNoGenesis` with the reason.
2. **The functional framework passes the test's network.** Done for tests
   that set `self.chain`: `_provision_ctam_server` starts the node's server
   for `self.chain`. A network without a genesis header fails the test at
   setup with that reason, not with a genesis mismatch at node startup.
3. **Every BNG network has a genesis header the server accepts.** Done for
   main and testnet3; signet and testnet4 are deferred to GIP-0008. The server
   refused the old genesis headers: their digest against $B_0$ missed their
   own `nBits`, since their nonces predated the nonce-first CTA-SHA256
   identity. Mined again on 2026-11-08 against $B_0$ with the ctam crate's
   `mine`, each checked two ways (the node's genesis header equals the
   bootstrap's byte for byte, and the server derives the node's
   `hashGenesisBlock`):

   | Network | `nBits` | Nonce | `hashGenesisBlock` |
   | --- | --- | ---: | --- |
   | main | `0x1f00ffff` | 24960 | `00005aec…0986ea` |
   | testnet3 | `0x1f00ffff` | 112810 | `00004b84…564e87` |

   Signet and testnet4 are the upstream public networks BNG keeps as Bitcoin
   defines them until its own public test network exists
   (`doc/gip/GIP-0008-bng-public-test-network/README.md`). Their tests are
   off, not failing: `DEFERRED_NETWORKS` in the bootstrap makes the
   functional framework skip a test whose node needs one of them
   (`feature_signet.py`, `tool_signet_miner.py`), and ctest disables
   `testnet4_miner_tests`. GIP-0008's "To do: tests deferred to this GIP"
   says how to reactivate them, with signet's mined nonce.
4. **A node restarted on another network gets that network's server.** Done.
   `TestNode.start` reads the network from the node's arguments
   (`network_from_args` in `test_framework/util.py`); when it is not the
   test's own, the framework starts a server for it on the node's
   `ctam_network_port` and passes its URL on the command line, which wins
   over `bitcoin.conf`.
5. **The unit harness serves each chain type.** Done. `CtamTestServerPort`
   in `src/test/util/setup_common.cpp` gives each chain type a port (regtest
   8080, main 8081, testnet3 8082, testnet4 8083, signet 8084); every fixture
   points `-ctamresturl` at its chain's server unless the command line names
   one, and checks genesis on every chain. `ctam_server_bootstrap.py
   --all-chains` starts them, and `run-all-tests.sh` and `tests/tools/run.sh`
   call it.

## Done when

`miner_tests`, `rpc_validateaddress`, `feature_config_args`,
`wallet_crosschain` and `mining_mainnet`'s start pass, or fail for a reason
that is not the network their server was started for; the signet and testnet4
tests are skipped with GIP-0008 as the reason.

## Not in this task

Several servers per node, or several searches per server. One server per
node stays the topology; `already-mining` makes the node give up the search
([0005](0005-already-mining-gives-up.md)).
