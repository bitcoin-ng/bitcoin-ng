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

- **Class** `FIXTURE`, **cost** cheap for 110 and 299, medium for 200,
  **issue** [0010](../../../issues/0010-finish-header-identity-change.md).
- **State** height 110 fixed, shown by the
  [unit run of 17:46](reports/2026-11-08-1746-unit.md); 299 fixed, shown by
  the [functional run of 21:50](reports/2026-11-08-2150-functional.md)
  (`feature_assumeutxo`, `wallet_assumeutxo`); 200, the fuzz target's, open.
  At 299 only the block hash changed: the UTXO set and its
  `hash_serialized` are Core's.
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

- **Class** `ARCHIVE`, **cost** deep, **issue**
  [0030](../../../issues/archive/0030-port-large-archive-ctam-tests.md).
- **State** fixed 2026-12-18. The two `trunk_hash` tests were replaced by
  `ctam_verifychain.py` and a restart test
  ([issue 0002](../../../issues/archive/0002-port-archive-ctam-tests.md));
  `ctam_restart_coordination.py` was rewritten as `ctam_server_store.py`, which
  took the restart test in, and the other four were deleted.
- The CTAM functional tests written for the archive server imported
  `test_framework.ctam_trunk_identity`, which is gone, or called archive
  routes. One side effect: `test_runner.py --help` failed, since it asks the
  first test for its help text.

## future-header-cached-forever

- **Class** `CLIENT`, **cost** cheap.
- **State** fixed in source; to be confirmed by a run.
- `ProcessBlockHeader` cached every invalid header's preimage, `time-too-new`
  included, so a header from too far in the future got `duplicate-invalid`
  forever. `feature_block.py` hung on "Accept a previously rejected future
  block at a later time" until the runner's 600 s limit.

## test-data-before-bng

- **Class** `FIXTURE` and `PARAMS`, **cost** cheap.
- **State** fixed, shown by the
  [functional run of 21:50](reports/2026-11-08-2150-functional.md), except
  `mining_basic`, fixed with
  [`rejected-header-cache`](#rejected-header-cache).
- Test expectations written for Bitcoin Core: a placeholder coinbase height
  that becomes the header's `nHeight` (`rpc_getchaintips`,
  `rpc_invalidateblock`), Core's prune height (`rpc_getblockfrompeer`),
  Core's signatures (`tool_utils`), a 144- or 4-block regtest interval
  (`rpc_blockchain`, `mining_basic`, `feature_versionbits_warning`), Core's
  check order and a header built without `nHeight` (`mining_basic`), Core's
  block byte count (`p2p_ibd_stalling`), Core's log line for a refused
  version, which names the block where BNG's names the peer (`feature_cltv`,
  `feature_dersig`), and Core's hashes in `rpc_dumptxoutset`.
  `rpc_getblockfrompeer` now computes its prune heights from its own blocks.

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

- **Class** `FIXTURE`, **cost** cheap.
- **State** fixed 2026-11-08, answering question 3 of
  [issue 0032](../../../issues/0032-test-questions-for-the-user.md):
  `feature_loadblock` passes alone, and in the
  [functional run of 2026-12-04 13:49](reports/2026-12-04-1349-functional.md).
  `linearize-hashes.py` writes each block
  id with its header's preimage id, SHA256d over the 119 header bytes, and
  `linearize-data.py` reads 119-byte headers and finds blocks by that id.
- `contrib/linearize/linearize-data.py` reads an 80-byte header and keys a
  block by SHA256d of it. A BNG header is 119 bytes and its block id needs
  the parent's CTAM state, so no block in the files matches the hash list:
  `feature_loadblock` imports none of its 100 blocks.

## unconnected-block-not-punished

- **Class** `CONSENSUS`, **cost** cheap once decided.
- **State** fixed 2026-12-17, answering question 4 of
  [issue 0032](../../../issues/0032-test-questions-for-the-user.md).
- `p2p_unrequested_blocks` sends a block whose parent the node lacks and
  waits for the node to disconnect it, as Core does. BNG's
  `MaybePunishNodeForBlock` (`src/net_processing.cpp`) did not punish
  `BLOCK_MISSING_PREV`; it now does, as Core does. `p2p_mutated_blocks` waits
  for the same disconnect and had the same cause.

## mutated-block-marks-index-failed

- **Class** `CLIENT`, **cost** cheap,
  **issue** [0003](../../../issues/archive/0003-mutated-block-marks-index-failed.md).
- **State** fixed 2026-12-27.
- `p2p_invalid_block`: after its mutated copies are rejected, the honest
  block's header arrives and the node never asks for the block. The index was
  not marked failed: the `block` message handler (`src/net_processing.cpp`)
  returned on a mutated block without removing its request, so the block
  stayed in flight from that peer. It removes the request now, as Core does.

## low-work-prefilter-off

- **Class** `CONSENSUS`, **cost** deep, **issue** [0004](../../../issues/0004-low-work-header-prefilter.md).
- **State** open, on question 5 of
  [issue 0032](../../../issues/0032-test-questions-for-the-user.md).
- `p2p_headers_sync_with_minchainwork`: the low-work header prefilter does not
  run where min-difficulty blocks are allowed, regtest included.

## mainnet-scenario-is-bitcoins

- **Class** `ARCHIVE`, **cost** deep, **issue** [0031](../../../issues/0031-mining-mainnet-bng-scenario.md).
- **State** blocked 2026-12-27: the test skips until its chain is mined on the
  final mainnet genesis, a check of
  [GIP-0006](../../GIP-0006-pre-genesis-checks/README.md) after GIP-0011 and
  GIP-0012. Question 12 of
  [issue 0032](../../../issues/0032-test-questions-for-the-user.md) answered
  2026-11-08: energy at 1008, memory +1 at 2016, mined once.
- `mining_mainnet` is rewritten for BNG's schedule, but its data file still
  holds a Bitcoin-difficulty mainnet chain mined on the old genesis.

## conf-rewrite-loses-server

- **Class** `INFRA`, **cost** cheap.
- **State** fixed, shown by the
  [functional run of 21:50](reports/2026-11-08-2150-functional.md):
  `feature_blocksdir` passes; `feature_config_args` and `wallet_crosschain`
  reach a deferred network and skip.
- The framework wrote each node's CTAM server into `bitcoin.conf`, and tests
  rewrite that file: `feature_blocksdir` with `initialize_datadir`,
  `feature_config_args` with `util.write_config`, and `wallet_crosschain` by
  renaming `[regtest]` to `[signet]`, which carried the regtest server's URL
  along. The node found no server (`No CTAM server at
  http://127.0.0.1:8080/`) or the wrong chain (`CTAM genesis check failed`).
  `TestNode.start` now passes the URL on the command line, for the network
  the node starts on. A skip raised by the start of a later node left the
  earlier ones unconnected, and shutdown failed on them; `start_nodes`
  connects them first.

## stale-template-gives-up

- **Class** `CLIENT`, **cost** cheap once decided.
- **State** open, no issue yet; seen in the
  [functional run of 2026-12-04 13:49](reports/2026-12-04-1349-functional.md),
  where the test passes when run alone.
- `rpc_generate` calls `generateblock` from six threads at once. When two
  templates are built on the same parent, the second search stops after the
  first block connects: `CtamMiningBackend::SolveHeader(ChainstateManager&, ...)`
  (`src/node/ctam_miner.cpp`) searches only while the header extends the
  active tip, and `GenerateBlock` (`src/rpc/mining.cpp`) reports the `false`
  as `Failed to make block.` Core mines a template that has gone stale and
  submits the block as a fork.

## rejected-header-cache

- **Class** `CONSENSUS`, **cost** cheap.
- **State** fixed 2026-12-27, answering question 1 of
  [issue 0032](../../../issues/0032-test-questions-for-the-user.md).
- `mining_basic` submits a header refused as `time-too-old`, mines 10
  blocks, submits it again and expects `time-too-old`. BNG answered
  `duplicate-invalid`: `ProcessBlockHeader` (`src/validation.cpp`) remembered
  the preimage of every refused header but one from the future, and answered
  from that cache before any check. The cache is gone, and the header is
  checked again, as Core does.
