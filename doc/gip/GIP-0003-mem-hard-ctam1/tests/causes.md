# Root causes

One heading per cause, named for what is wrong, so a report and the ledger can
link to it. Each says its class ([`error-classes.md`](error-classes.md)), its
cost, the tests it holds back, the card on
[`doc/issues/`](../../../issues/kanban.yaml) that fixes it while it is open,
and its state. A fixed cause stays here with the run that
showed it fixed.

## info-field-rename

- **Class** `API`, **cost** cheap.
- **State** fixed in the working tree, shown by the
  [unit run of 17:26](reports/2026-11-08-1726-unit.md).
- ctam's `0d6629e` renamed `GET /info`'s `resize_seed_blob_sha256` to
  `seed_blob_sha256` and `n` to `initial_context_size`. The client required
  the old names, so every node failed its startup handshake: 47 unit suites
  (179 cases), and the functional suite's chain cache, so no functional test
  ran.

## context-field-rename

- **Class** `API`, **cost** cheap.
- **State** fixed in the working tree, shown by the
  [unit run of 17:27](reports/2026-11-08-1727-unit.md).
- ctam's `47d1130` renamed the context route's `address` to
  `composite_index`. The client required `address`, so the first lookup of a
  block's context failed: 21 unit suites, hidden behind the handshake until
  `info-field-rename` was fixed.

## old-header-fixtures

- **Class** `FIXTURE`, **cost** cheap.
- **State** fixed in the working tree, shown by the
  [unit run of 17:46](reports/2026-11-08-1746-unit.md): one converter,
  `BngBlockVectorFromLegacyBytes`, now writes the nonce first.
- Mainnet blocks kept as hex in the unit tests and the benchmark were
  serialized with the nonce last. Read with the nonce first, their
  transactions shift and the merkle root no longer extracts:
  `bloom_tests`, `merkleblock_tests`, `bench_sanity_check`.

## assumeutxo-hashes

- **Class** `FIXTURE`, **cost** cheap for 110, medium for 200 and 299,
  **issue** [0010](../../../issues/0010-finish-header-identity-change.md).
- **State** height 110 fixed in the working tree, shown by the
  [unit run of 17:46](reports/2026-11-08-1746-unit.md); 200 and 299 open
  (`feature_assumeutxo.py`).
- Regtest's assumeutxo data names block hashes at heights 110, 200 and 299
  that the CTAM-hashed test chains do not have, so a snapshot is refused
  (`assumeutxo block hash in snapshot metadata not recognized`):
  `validation_chainstate_tests`, `validation_chainstatemanager_tests`.

## unit-server-is-regtest-only

- **Class** `INFRA`, **cost** deep, **issue** [0001](../../../issues/0001-ctam-server-per-network.md).
- **State** fixed in source for main, testnet3 and regtest; signet and
  testnet4 deferred to GIP-0008, their tests skipped; to be confirmed by a run.
- The test harnesses start servers on regtest's genesis only. A test on
  another network either connects a header the server cannot place
  (`miner_tests`, on mainnet parameters: `parent-not-connected` for a parent
  that is mainnet's genesis, `d73105e6…`), or its node refuses the server at
  startup (`rpc_validateaddress`, `tool_signet_miner`, `feature_config_args`).
  A server for those networks cannot start yet: the server refuses their
  genesis headers, whose digests miss their own `nBits`.

## no-lineage-on-checkblock

Superseded by `unit-server-is-regtest-only`: the lineage repair is right; the
server held another network's chain.


- **Class** `CLIENT`, **cost** medium, **issue** [0001](../../../issues/0001-ctam-server-per-network.md).
- **State** open.
- `miner_tests/CreateNewBlock_validity` checks an unsolved template with
  proof of work and expects `high-hash`. The node sends the header to a server
  that does not hold its parent and reports `ctam-state-mismatch ...
  parent-not-connected`. `CtamMiningBackend::GetPowHash` repairs the lineage
  only when it is given a parent index.

## archive-tests

- **Class** `ARCHIVE`, **cost** deep, **issue** [0002](../../../issues/0002-port-archive-ctam-tests.md).
- **State** open.
- The CTAM functional tests written for the archive server import
  `test_framework.ctam_trunk_identity`, which is gone, or call archive routes.
  One side effect: `test_runner.py --help` fails, since it asks the first
  test, `ctam_mining_flows.py`, for its help text.

## future-header-cached-forever

- **Class** `CLIENT`, **cost** cheap.
- **State** fixed in source; to be confirmed by a run.
- `ProcessBlockHeader` cached every invalid header's preimage, `time-too-new`
  included, so a header from too far in the future got `duplicate-invalid`
  forever. `feature_block.py` hung on "Accept a previously rejected future
  block at a later time" until the runner's 600 s limit.

## test-data-before-bng

- **Class** `FIXTURE` and `PARAMS`, **cost** cheap.
- **State** fixed in source; to be confirmed by a run.
- Test expectations written for Bitcoin Core: a placeholder coinbase height
  that becomes the header's `nHeight` (`rpc_getchaintips`,
  `rpc_invalidateblock`), Core's prune height (`rpc_getblockfrompeer`),
  Core's signatures (`tool_utils`), a 144- or 4-block regtest interval
  (`rpc_blockchain`, `mining_basic`, `feature_versionbits_warning`), Core's
  check order (`mining_basic`), and Core's block byte count
  (`p2p_ibd_stalling`).

## block-record-size

- **Class** `FIXTURE`, **cost** cheap.
- **State** fixed, shown by the
  [functional run of 20:56](reports/2026-11-08-2056-functional.md).
- Byte offsets and file counts sized for Core's 80-byte header. On regtest a
  BNG block record takes 298 bytes and the genesis record 355:
  `feature_init` wrote over genesis alone, which `-checkblocks` skips, and
  `feature_remove_pruned_files_on_startup` counted Core's 4 files after
  pruning where 800 blocks leave 6.

## core-chain-constants

- **Class** `FIXTURE`, **cost** cheap.
- **State** fixed, shown by the
  [functional run of 20:56](reports/2026-11-08-2056-functional.md).
- Values computed from Core's regtest chain: `rpc_scanblocks`'s BIP158 false
  positive for the genesis coinbase, keyed by Core's genesis hash, and
  `rpc_getblockstats`'s block data, which it generates itself with
  `--gen-test-data`.

## child-test-shares-port

- **Class** `INFRA`, **cost** cheap.
- **State** fixed, shown by the
  [functional run of 20:56](reports/2026-11-08-2056-functional.md).
- `feature_framework_startup_failures` runs child tests with its own
  portseed. Its CTAM server held `ctam_port(0)`, so each child found the port
  taken and skipped instead of failing as expected.

## linearize-reads-core-headers

- **Class** `FIXTURE`, **cost** medium.
- **State** the hang fixed, shown by the
  [functional run of 20:56](reports/2026-11-08-2056-functional.md); the
  port open, a decision.
- `contrib/linearize/linearize-data.py` reads an 80-byte header and keys a
  block by SHA256d of it. A BNG header is 119 bytes and its block id needs
  the parent's CTAM state, so no block in the files matches the hash list:
  `feature_loadblock` imports none of its 100 blocks.

## unconnected-block-not-punished

- **Class** `CONSENSUS`, **cost** cheap once decided.
- **State** open, a decision.
- `p2p_unrequested_blocks` sends a block whose parent the node lacks and
  waits for the node to disconnect it, as Core does. BNG's
  `MaybePunishNodeForBlock` (`src/net_processing.cpp`) does not punish
  `BLOCK_MISSING_PREV`; the node logs `prev-blk-not-found` and keeps the peer.

## mutated-block-marks-index-failed

- **Class** `CONSENSUS`, **cost** medium, **issue** [0003](../../../issues/0003-mutated-block-marks-index-failed.md).
- **State** open.
- `p2p_invalid_block`: after its mutated copies are rejected, the honest
  block's header arrives and the node never asks for the block.

## low-work-prefilter-off

- **Class** `CONSENSUS`, **cost** deep, **issue** [0004](../../../issues/0004-low-work-header-prefilter.md).
- **State** open, a decision.
- `p2p_headers_sync_with_minchainwork`: the low-work header prefilter does not
  run where min-difficulty blocks are allowed, regtest included.

## mainnet-scenario-is-bitcoins

- **Class** `ARCHIVE`, **cost** deep, **issue** [0002](../../../issues/0002-port-archive-ctam-tests.md).
- **State** open.
- `mining_mainnet` replays a Bitcoin-difficulty mainnet chain mined on the old
  genesis; BNG's mainnet needs its own scenario.
