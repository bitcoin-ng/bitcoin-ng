# Unit tests

Every ctest suite of `build_all_test`, 160 in all, grouped by what it
exercises. One ctest entry is one Boost suite run by `test_bitcoin` (plus
`univalue`, `secp256k1`, `mptest`, `bench_sanity_check` and `ipc_tests`).
They run serially against one ctam server on port 8080; `tools/run.sh unit`
does that. The tables are the latest run's, regenerated with
`tools/overview.py table` from its file in `reports/data/`.

Latest run: [2026-11-08 19:10](reports/2026-11-08-1910-unit.md).

## Statistics

| Status | Tests | Share |
| --- | ---: | ---: |
| pass | 159 | 99% |
| skip | 1 | 1% |
| total | 160 | |

| Theme | Tests | Pass | Fail | Skip |
| --- | ---: | ---: | ---: | ---: |
| Consensus, validation and mining | 43 | 42 | 0 | 1 |
| Utilities and third-party | 29 | 29 | 0 | 0 |
| Crypto, encoding and keys | 21 | 21 | 0 | 0 |
| P2P and networking | 17 | 17 | 0 | 0 |
| Mempool, policy and fees | 14 | 14 | 0 | 0 |
| Wallet | 13 | 13 | 0 | 0 |
| BNG and CTAM | 12 | 12 | 0 | 0 |
| Indexes, storage and node | 11 | 11 | 0 | 0 |

## Every suite

### BNG and CTAM

| Test | Status | Seconds | Class | Signature |
| --- | --- | ---: | --- | --- |
| `bng_bip324_identity_tests` | pass | 0.1 |  |  |
| `bng_bip32_identity_tests` | pass | 0.1 |  |  |
| `bng_bloom_tests` | pass | 0.1 |  |  |
| `bng_header_tests` | pass | 0.1 |  |  |
| `bng_network_identity_values_tests` | pass | 0.1 |  |  |
| `bng_reencode_helpers_tests` | pass | 0.1 |  |  |
| `bng_regtest_init_tests` | pass | 0.5 |  |  |
| `bng_replay_protection_tests` | pass | 0.1 |  |  |
| `ctam_initial_state_tests` | pass | 0.1 |  |  |
| `ctam_miner_tests` | pass | 0.2 |  |  |
| `ctam_rest_client_tests` | pass | 0.1 |  |  |
| `ctam_trunk_identity_tests` | pass | 0.1 |  |  |

### Consensus, validation and mining

| Test | Status | Seconds | Class | Signature |
| --- | --- | ---: | --- | --- |
| `blockchain_tests` | pass | 0.8 |  |  |
| `blockencodings_tests` | pass | 0.1 |  |  |
| `blockmanager_tests` | pass | 0.9 |  |  |
| `chainstate_write_tests` | pass | 0.1 |  |  |
| `checkqueue_tests` | pass | 0.5 |  |  |
| `coins_tests` | pass | 0.4 |  |  |
| `coins_tests_base` | pass | 0.6 |  |  |
| `coins_tests_dbbase` | pass | 1.7 |  |  |
| `coinscachepair_tests` | pass | 0.1 |  |  |
| `coinselection_tests` | pass | 0.2 |  |  |
| `coinselector_tests` | pass | 5.3 |  |  |
| `coinstatsindex_tests` | pass | 0.9 |  |  |
| `descriptor_tests` | pass | 0.3 |  |  |
| `disconnected_transactions` | pass | 0.5 |  |  |
| `merkle_tests` | pass | 0.2 |  |  |
| `merkleblock_tests` | pass | 0.1 |  |  |
| `miner_tests` | pass | 2.1 |  |  |
| `miniscript_tests` | pass | 0.4 |  |  |
| `multisig_tests` | pass | 0.1 |  |  |
| `pmt_tests` | pass | 0.1 |  |  |
| `pow_tests` | pass | 0.1 |  |  |
| `script_assets_tests` | pass | 0.1 |  |  |
| `script_p2sh_tests` | pass | 0.1 |  |  |
| `script_parse_tests` | pass | 0.1 |  |  |
| `script_segwit_tests` | pass | 0.1 |  |  |
| `script_standard_tests` | pass | 0.1 |  |  |
| `script_tests` | pass | 0.5 |  |  |
| `scriptnum_tests` | pass | 0.1 |  |  |
| `scriptpubkeyman_tests` | pass | 0.1 |  |  |
| `sighash_tests` | pass | 0.2 |  |  |
| `sigopcount_tests` | pass | 0.1 |  |  |
| `skiplist_tests` | pass | 0.2 |  |  |
| `testnet4_miner_tests` | skip | 0.0 | UNKNOWN | Disabled |
| `transaction_tests` | pass | 0.9 |  |  |
| `txvalidation_tests` | pass | 0.5 |  |  |
| `txvalidationcache_tests` | pass | 1.0 |  |  |
| `validation_block_tests` | pass | 4.0 |  |  |
| `validation_chainstate_tests` | pass | 0.6 |  |  |
| `validation_chainstatemanager_tests` | pass | 6.6 |  |  |
| `validation_flush_tests` | pass | 0.1 |  |  |
| `validation_tests` | pass | 0.1 |  |  |
| `validationinterface_tests` | pass | 0.1 |  |  |
| `versionbits_tests` | pass | 0.3 |  |  |

### Crypto, encoding and keys

| Test | Status | Seconds | Class | Signature |
| --- | --- | ---: | --- | --- |
| `amount_tests` | pass | 0.1 |  |  |
| `arith_uint256_tests` | pass | 0.1 |  |  |
| `base32_tests` | pass | 0.1 |  |  |
| `base58_tests` | pass | 0.1 |  |  |
| `base64_tests` | pass | 0.1 |  |  |
| `bech32_tests` | pass | 0.1 |  |  |
| `bip32_tests` | pass | 0.1 |  |  |
| `bswap_tests` | pass | 0.1 |  |  |
| `compress_tests` | pass | 0.1 |  |  |
| `crypto_tests` | pass | 0.5 |  |  |
| `hash_tests` | pass | 0.1 |  |  |
| `key_io_tests` | pass | 0.1 |  |  |
| `key_tests` | pass | 0.1 |  |  |
| `random_tests` | pass | 1.0 |  |  |
| `secp256k1_exhaustive_tests` | pass | 2.7 |  |  |
| `secp256k1_noverify_tests` | pass | 6.4 |  |  |
| `secp256k1_tests` | pass | 13.9 |  |  |
| `serfloat_tests` | pass | 0.2 |  |  |
| `serialize_tests` | pass | 0.1 |  |  |
| `streams_tests` | pass | 0.1 |  |  |
| `uint256_tests` | pass | 0.1 |  |  |

### Indexes, storage and node

| Test | Status | Seconds | Class | Signature |
| --- | --- | ---: | --- | --- |
| `blockfilter_index_tests` | pass | 1.1 |  |  |
| `caches_tests` | pass | 0.1 |  |  |
| `dbwrapper_tests` | pass | 0.3 |  |  |
| `flatfile_tests` | pass | 0.1 |  |  |
| `interfaces_tests` | pass | 2.3 |  |  |
| `ipc_tests` | pass | 0.1 |  |  |
| `node_init_tests` | pass | 0.3 |  |  |
| `node_warnings_tests` | pass | 0.1 |  |  |
| `rest_tests` | pass | 0.1 |  |  |
| `rpc_tests` | pass | 0.2 |  |  |
| `txindex_tests` | pass | 0.5 |  |  |

### Mempool, policy and fees

| Test | Status | Seconds | Class | Signature |
| --- | --- | ---: | --- | --- |
| `cluster_linearize_tests` | pass | 0.1 |  |  |
| `cuckoocache_tests` | pass | 0.3 |  |  |
| `feefrac_tests` | pass | 0.1 |  |  |
| `mempool_tests` | pass | 0.1 |  |  |
| `miniminer_tests` | pass | 1.9 |  |  |
| `orphanage_tests` | pass | 0.2 |  |  |
| `policy_fee_tests` | pass | 0.1 |  |  |
| `policyestimator_tests` | pass | 0.4 |  |  |
| `rbf_tests` | pass | 1.1 |  |  |
| `txdownload_tests` | pass | 0.9 |  |  |
| `txgraph_tests` | pass | 0.2 |  |  |
| `txpackage_tests` | pass | 3.3 |  |  |
| `txreconciliation_tests` | pass | 0.1 |  |  |
| `txrequest_tests` | pass | 0.6 |  |  |

### P2P and networking

| Test | Status | Seconds | Class | Signature |
| --- | --- | ---: | --- | --- |
| `addrman_tests` | pass | 0.7 |  |  |
| `banman_tests` | pass | 0.1 |  |  |
| `bip324_tests` | pass | 0.3 |  |  |
| `bloom_tests` | pass | 0.1 |  |  |
| `denialofservice_tests` | pass | 0.1 |  |  |
| `httpserver_tests` | pass | 0.1 |  |  |
| `i2p_tests` | pass | 0.1 |  |  |
| `minisketch_tests` | pass | 0.1 |  |  |
| `net_peer_connection_tests` | pass | 0.1 |  |  |
| `net_peer_eviction_tests` | pass | 0.1 |  |  |
| `net_tests` | pass | 0.8 |  |  |
| `netbase_tests` | pass | 0.1 |  |  |
| `pcp_tests` | pass | 0.1 |  |  |
| `peerman_tests` | pass | 0.1 |  |  |
| `sock_tests` | pass | 0.1 |  |  |
| `timeoffsets_tests` | pass | 0.1 |  |  |
| `torcontrol_tests` | pass | 0.1 |  |  |

### Utilities and third-party

| Test | Status | Seconds | Class | Signature |
| --- | --- | ---: | --- | --- |
| `allocator_tests` | pass | 0.1 |  |  |
| `argsman_tests` | pass | 0.2 |  |  |
| `bench_sanity_check` | pass | 24.7 |  |  |
| `blockfilter_tests` | pass | 0.1 |  |  |
| `common_url_tests` | pass | 0.1 |  |  |
| `compilerbug_tests` | pass | 0.1 |  |  |
| `fs_tests` | pass | 0.1 |  |  |
| `getarg_tests` | pass | 0.1 |  |  |
| `logging_tests` | pass | 0.1 |  |  |
| `mptest` | pass | 0.0 |  |  |
| `pool_tests` | pass | 0.1 |  |  |
| `prevector_tests` | pass | 0.2 |  |  |
| `raii_event_tests` | pass | 0.1 |  |  |
| `result_tests` | pass | 0.1 |  |  |
| `reverselock_tests` | pass | 0.1 |  |  |
| `sanity_tests` | pass | 0.1 |  |  |
| `scheduler_tests` | pass | 0.1 |  |  |
| `settings_tests` | pass | 0.1 |  |  |
| `span_tests` | pass | 0.1 |  |  |
| `sync_tests` | pass | 0.1 |  |  |
| `system_ram_tests` | pass | 0.1 |  |  |
| `system_tests` | pass | 0.1 |  |  |
| `translation_tests` | pass | 0.1 |  |  |
| `univalue_object_test` | pass | 0.0 |  |  |
| `univalue_test` | pass | 0.0 |  |  |
| `util_string_tests` | pass | 0.1 |  |  |
| `util_tests` | pass | 0.1 |  |  |
| `util_threadnames_tests` | pass | 0.1 |  |  |
| `util_trace_tests` | pass | 0.1 |  |  |

### Wallet

| Test | Status | Seconds | Class | Signature |
| --- | --- | ---: | --- | --- |
| `db_tests` | pass | 0.3 |  |  |
| `feebumper_tests` | pass | 0.1 |  |  |
| `group_outputs_tests` | pass | 0.3 |  |  |
| `init_tests` | pass | 0.1 |  |  |
| `ismine_tests` | pass | 0.1 |  |  |
| `psbt_wallet_tests` | pass | 0.2 |  |  |
| `spend_tests` | pass | 1.1 |  |  |
| `wallet_crypto_tests` | pass | 0.4 |  |  |
| `wallet_rpc_tests` | pass | 0.1 |  |  |
| `wallet_tests` | pass | 3.7 |  |  |
| `wallet_transaction_tests` | pass | 0.1 |  |  |
| `walletdb_tests` | pass | 0.1 |  |  |
| `walletload_tests` | pass | 0.1 |  |  |

