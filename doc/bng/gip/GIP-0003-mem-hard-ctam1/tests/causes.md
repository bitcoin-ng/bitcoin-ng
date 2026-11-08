# Root causes

One heading per cause, named for what is wrong, so a report and the ledger can
link to it. Each says its class ([`error-classes.md`](error-classes.md)), its
cost, the tests it holds back, the work item in
[`../api-update-and-consensus-sync.md`](../api-update-and-consensus-sync.md)
that fixes it, and its state. A fixed cause stays here with the run that
showed it fixed.

## info-field-rename

- **Class** `API`, **cost** cheap, **item** API-01.
- **State** fixed in the working tree, shown by the
  [unit run of 17:26](reports/2026-11-08-1726-unit.md).
- ctam's `0d6629e` renamed `GET /info`'s `resize_seed_blob_sha256` to
  `seed_blob_sha256` and `n` to `initial_context_size`. The client required
  the old names, so every node failed its startup handshake: 47 unit suites
  (179 cases), and the functional suite's chain cache, so no functional test
  ran.

## context-field-rename

- **Class** `API`, **cost** cheap, **item** API-02.
- **State** fixed in the working tree, shown by the
  [unit run of 17:27](reports/2026-11-08-1727-unit.md).
- ctam's `47d1130` renamed the context route's `address` to
  `composite_index`. The client required `address`, so the first lookup of a
  block's context failed: 21 unit suites, hidden behind the handshake until
  `info-field-rename` was fixed.

## old-header-fixtures

- **Class** `FIXTURE`, **cost** cheap, **item** FIX-01 (STATUS "Finish the header identity change").
- **State** fixed in the working tree, shown by the
  [unit run of 17:46](reports/2026-11-08-1746-unit.md): one converter,
  `BngBlockVectorFromLegacyBytes`, now writes the nonce first.
- Mainnet blocks kept as hex in the unit tests and the benchmark were
  serialized with the nonce last. Read with the nonce first, their
  transactions shift and the merkle root no longer extracts:
  `bloom_tests`, `merkleblock_tests`, `bench_sanity_check`.

## assumeutxo-hashes

- **Class** `FIXTURE`, **cost** cheap for 110, medium for 200 and 299,
  **items** FIX-02 and FIX-03 (STATUS "Finish the header identity change").
- **State** height 110 fixed in the working tree, shown by the
  [unit run of 17:46](reports/2026-11-08-1746-unit.md); 200 and 299 open
  (`feature_assumeutxo.py`).
- Regtest's assumeutxo data names block hashes at heights 110, 200 and 299
  that the CTAM-hashed test chains do not have, so a snapshot is refused
  (`assumeutxo block hash in snapshot metadata not recognized`):
  `validation_chainstate_tests`, `validation_chainstatemanager_tests`.

## unit-server-is-regtest-only

- **Class** `INFRA`, **cost** deep, **task** [0001](../tasks/0001-ctam-server-per-network.md).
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


- **Class** `CLIENT`, **cost** medium, **item** CLI-01.
- **State** open.
- `miner_tests/CreateNewBlock_validity` checks an unsolved template with
  proof of work and expects `high-hash`. The node sends the header to a server
  that does not hold its parent and reports `ctam-state-mismatch ...
  parent-not-connected`. `CtamMiningBackend::GetPowHash` repairs the lineage
  only when it is given a parent index.

## archive-tests

- **Class** `ARCHIVE`, **cost** deep, **item** FUN-02.
- **State** open.
- The CTAM functional tests written for the archive server import
  `test_framework.ctam_trunk_identity`, which is gone, or call archive routes.
  One side effect: `test_runner.py --help` fails, since it asks the first
  test, `ctam_mining_flows.py`, for its help text.

## future-header-cached-forever

- **Class** `CLIENT`, **cost** cheap, **item** CLI-02.
- **State** fixed in source; to be confirmed by a run.
- `ProcessBlockHeader` cached every invalid header's preimage, `time-too-new`
  included, so a header from too far in the future got `duplicate-invalid`
  forever. `feature_block.py` hung on "Accept a previously rejected future
  block at a later time" until the runner's 600 s limit.

## test-data-before-bng

- **Class** `FIXTURE` and `PARAMS`, **cost** cheap, **items** FIX-04 to FIX-09.
- **State** fixed in source; to be confirmed by a run.
- Test expectations written for Bitcoin Core: a placeholder coinbase height
  that becomes the header's `nHeight` (`rpc_getchaintips`,
  `rpc_invalidateblock`), Core's prune height (`rpc_getblockfrompeer`),
  Core's signatures (`tool_utils`), a 144- or 4-block regtest interval
  (`rpc_blockchain`, `mining_basic`, `feature_versionbits_warning`), Core's
  check order (`mining_basic`), and Core's block byte count
  (`p2p_ibd_stalling`).

## mutated-block-marks-index-failed

- **Class** `CONSENSUS`, **cost** medium, **task** [0003](../tasks/0003-mutated-block-marks-index-failed.md).
- **State** open.
- `p2p_invalid_block`: after its mutated copies are rejected, the honest
  block's header arrives and the node never asks for the block.

## low-work-prefilter-off

- **Class** `CONSENSUS`, **cost** deep, **task** [0004](../tasks/0004-low-work-header-prefilter.md).
- **State** open, a decision.
- `p2p_headers_sync_with_minchainwork`: the low-work header prefilter does not
  run where min-difficulty blocks are allowed, regtest included.

## mainnet-scenario-is-bitcoins

- **Class** `ARCHIVE`, **cost** deep, **task** [0002](../tasks/0002-port-archive-ctam-tests.md).
- **State** open.
- `mining_mainnet` replays a Bitcoin-difficulty mainnet chain mined on the old
  genesis; BNG's mainnet needs its own scenario.
