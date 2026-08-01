# Broken tests

## C++ unit tests (`./run-all-tests.sh cpp-unit-tests`)

**None. 158/158 pass** as of the GIP-0003 `nHeight` header change (2026-08-01).

The 28 failures listed here previously were all fallout of adding `nHeight` to the header
(`doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/add-block-height-into-header.md`), in five
groups. Recorded because each group is a *pattern* that will recur the next time the header or the
regtest chain changes, not because the individual tests were interesting.

### 1. The CTAM-mined regtest chain's block hashes moved

Every block hash changed, because the header bytes changed.

- `src/test/util/setup_common.cpp` — `TestChain100Setup`'s hard-coded height-100 tip hash. This
  one assert aborted ~20 suites, so it dominated the failure list
  (`blockchain_tests`, `bloom_tests`, `interfaces_tests`, `txindex_tests`, `wallet_tests`, …).
- `src/kernel/chainparams.cpp` — regtest `m_assumeutxo_data` height-110 `blockhash`
  (`validation_chainstate_tests`, `validation_chainstatemanager_tests`). `hash_serialized` and
  `m_chain_tx_count` did **not** move: the UTXO set is content-identical, only the block hash
  naming it changed.

Both values are deterministic — CTAM mining scans nonces from 0 — so they are re-derivable by
running the fixture and reading the hash out of the log, not by guessing.

### 2. Test helpers that re-parent a block template without fixing the header height

`BlockAssembler::CreateNewBlock()` builds for the **active tip**. Three fixtures then rewrite
`hashPrevBlock` to point at some other parent and patch up the coinbase (`nLockTime`, the BIP34
scriptSig) — but not the header's own height, so the block became `bad-height`.

- `src/test/blockfilter_index_tests.cpp` `BuildChainTestingSetup::CreateBlock`
- `src/test/validation_block_tests.cpp` `MinerTestingSetup::Block`
- `src/bench/wallet_create_tx.cpp` (hand-built block, same class of omission)

**If you re-parent a block, `nHeight` follows the new parent exactly like the BIP34 commitment
does.** The two are cross-checked against each other (`bad-cb-height`), so fixing one and not the
other just moves the failure.

### 3. Hard-coded serialized sizes

- `src/test/blockmanager_tests.cpp` — `TEST_BLOCK_SIZE` was the literal `116`. Now derived as
  `BNG_HEADER_V2_SIZE + 1` with a `static_assert`, so the next header change is a compile error
  rather than an off-by-N in a usage assertion.
- `src/headerssync.cpp` — `sizeof(CompressedHeader)` static assert (84 → 88).

### 4. Legacy Bitcoin Core test vectors

Core's data files carry 80-byte-header blocks, which BNG cannot parse.

- `src/test/util/setup_common.cpp` `BngBlockVectorFromLegacyHex()` splices the BNG-only header
  fields into a legacy hex block. It needed the new 4-byte `nHeight` too
  (`bloom_tests`, `merkleblock_tests`).
- `src/test/data/blockfilters.json` — already stored in BNG header format, so each block vector
  needed `nHeight` inserted. **The expected filters had to be regenerated as well**: BIP158 keys
  the GCS filter's siphash on the *block hash*, so changing the header changes the encoded filter
  and the filter header even though the transactions are untouched. The regenerated filters have
  the same byte lengths as before (same element sets, different keys), which is the check that
  says the block bodies still parse correctly.

### 5. A stale expected reject-reason string

- `src/test/miner_tests.cpp` expected Core's `"proof of work failed"` debug string. BNG's comes
  from `CtamVerificationStatus::INVALID_HEADER` and reads
  `"CTA-SHA256 digest does not meet the expected work requirement"`. Unrelated to `nHeight` —
  it had been stale since CTAM verification gained typed outcomes — but it surfaced in the same
  sweep.

### Note on running the suite

`ctest` shares **one** CTAM daemon across every suite in a run (`run-all-tests.sh` starts it).
Running two `ctest` invocations concurrently, or reusing a daemon whose trunk was left somewhere
by a previous run, produces a large, convincing and entirely spurious failure list —
`mining job not found`, `a mining job is already running`, `branch-not-found`,
`persistence is out of sync`, `context_size N does not match expected`. If you see those, the
daemon is contended or dirty; restart it and re-run before believing anything.

## Functional tests (`./run-all-tests.sh functional-python-tests`)

Not re-run since the header change. The framework was updated (119-byte header, nonce at 115,
`create_block()` fills `nHeight` from the template or the coinbase's BIP34 commitment), and the
regtest genesis hash was updated in the four tests that hard-code it, but cached chain data and
persisted CTAM state directories are invalidated by the header change and must be dropped before
the suite means anything.
