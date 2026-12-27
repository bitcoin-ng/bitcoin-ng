# GIP-0003 on the CTAM server 1.0 — ChangeLog

What has landed on `feat/GIP-0003-mem-hard-ctam1` since the node moved to the CTAM server 1.0.
Open work is on BNG's board, [`doc/issues/`](../../issues/kanban.yaml); how the result behaves is in
[`reference-ctam-1.0-behavior.md`](reference-ctam-1.0-behavior.md).

Consensus is unchanged: the two dials, their alternation by week, the memory step, the chainwork,
and the block id as its CTA-SHA256 digest are as GIP-0003 defined them. Everything below changes
how the node reaches the state that digest needs, and what the header looks like.

---

## 2026-12-27

### A mutated block frees its request

- **The `block` message handler removes the request for a block it finds mutated**, as Core does.
  The honest block has the same header, and the node asked for nothing while the mutated copy's
  request stayed in flight. The index is found by the header's bytes, without a CTAM round trip.
- **Tests.** `p2p_invalid_block.py` passes over both transports
  ([issue 0003](../../issues/archive/0003-mutated-block-marks-index-failed.md)).

### A refused header is checked again

- **The cache of refused headers is gone.** `ChainstateManager::ProcessBlockHeader` checks a
  resubmitted header again and answers with its reason, such as `time-too-old`, where it answered
  `duplicate-invalid`. Every peer that sends such a header is punished, not only the first. A header
  refused for its proof of work costs a CTAM round trip each time it is sent; every other refusal
  comes before that call.
- **A header whose parent is reconsidered is accepted.** The cache kept refusing it after
  `reconsiderblock`.
- **Tests.** `mining_basic.py` passes; `rpc_invalidateblock.py` has a case for the reconsidered
  parent.

## 2026-12-19

### A running node repairs at most two epochs

- **`RepairCtamLineage`** (`src/node/ctam_sync.cpp`) is the one repair of a missing lineage, used
  by mining and by verification. It counts the blocks the server lacks on the walk back and stops
  at `CTAM_REPAIR_MAX_EPOCHS` (2) retarget intervals: past that it connects nothing, logs an error
  and throws `CtamRepairLimitError`. Mining returns it as an RPC error and verification as
  "cannot tell". A node start still connects the whole active chain
  ([the node and the CTAM server](architecture/node-and-server.md#a-running-node-repairs-at-most-two-epochs)).
- **`ctam_server_store.py`** holds the limit at both sides: a server two epochs behind a running
  node is repaired by the next `generate`, and one a block further behind, or emptied, is refused
  until the node restarts.

## 2026-12-18

### The archive server's tests are gone

- **`ctam_server_store.py`** takes the place of `ctam_restart_coordination.py` and
  `ctam_server_restart.py`. It tests the node against the store of its CTAM server at an epoch of
  12 blocks: the server restarted, killed, emptied, behind the node, holding a fork the node left,
  absent, and refusing a store with a gap. Each case ends with the server holding the node's
  chain, and node starts are held to the number of blocks they connect.
- **Deleted:** `ctam_chained_trunk_hash.py`, `ctam_node_isolation.py`, `ctam_mining_flows.py` and
  `interface_ctam_rest_mining.py`. Their subjects were the trunk, a server per node as a
  correctness rule, a client-side fast-forward, and the server's own contract
  ([issue 0030](../../issues/archive/0030-port-large-archive-ctam-tests.md)).
- **Mining connects a missing lineage.** A node whose server lost its store could not mine until
  it restarted: `POST /mine` answered `parent-not-connected` and only verification made the
  repair. `CtamMiningBackend::SolveHeader` on the active tip now connects the tip's lineage and
  searches again.
- **`assert_ctam_holds_chain`** in the test framework: a node's server holds every block of its
  active chain.

## 2026-12-17

### A block on an unknown parent is misbehaviour

- **`BLOCK_MISSING_PREV` is punished, as in Core.** A peer that sends a full block whose parent the
  node lacks is disconnected. So is a peer whose headers batch attaches to a block the node holds
  and then names a parent that is not the header before it: the node cannot check that link before
  it derives each header's id, so the break shows as `prev-blk-not-found`.
- **A batch that attaches to nothing is still not punished.** A headers batch or a compact block
  whose first parent is unknown gets a `getheaders`, and its handler returns before any header is
  processed.
- **Tests.** `p2p_unrequested_blocks.py` and `p2p_mutated_blocks.py` pass;
  `p2p_header_height_claims.py` has a case for the batch that attaches and then breaks.

## 2026-12-04

### Regtest periods

- **`-test=epochblocks=N`.** A regtest node may shorten its epoch to $N$ blocks, $12 \le N \le
  1008$: `nPowTargetTimespan` and `dual_pow_week_seconds` become $N \times 600$ s. Every other
  network keeps 1008, and so does regtest without the option.
- **The node checks the server's epoch.** At startup, beside the identity and genesis checks, the
  node refuses a CTAM server whose `epoch_blocks` is not `DifficultyAdjustmentInterval()`, on every
  network.
- **One attribute in a test.** `epoch_blocks` in `set_test_params` gives every node the option and
  starts its server with `--epoch N --big-period 6`. `feature_dual_pow.py --epochblocks=24` runs in
  the default list; the 1008 run stays in the extended list.

## 2026-11-08

### The node follows the server's contract again

- **`GET /info`.** The client reads `seed_blob_sha256` and `initial_context_size`, the names
  ctam's `0d6629e` gave them. 47 unit suites and the functional chain cache were blocked on it.
- **The context route.** The client reads `composite_index`, the name ctam's `47d1130` gave the
  context route's `address`. 21 unit suites were blocked on it.
- **`run-local-ctam.sh`** starts the server through `test/ctam/ctam_server_bootstrap.py`, which
  gained `--state-dir`, and stops it on SIGTERM as on Ctrl+C. It had passed archive flags the
  1.0 binary refuses.
- **A header from too far in the future is not cached as rejected.** `ProcessBlockHeader` does
  not cache a `BLOCK_TIME_FUTURE` rejection; `feature_block.py` hung on it.
- **No crash on a headers message while the server is unreachable.** `ProcessHeadersMessage`
  returns whenever the batch was not processed, before `assert(pindexLast)`.

### Test data written for Bitcoin Core

- **Legacy mainnet blocks** are spliced into BNG blocks with the nonce first
  (`BngBlockVectorFromLegacyBytes`): `bloom_tests`, `merkleblock_tests`, `bench_sanity_check`.
- **Regtest's assumeutxo hash at height 110** follows the nonce-first header:
  `validation_chainstate_tests`, `validation_chainstatemanager_tests`.
- **Real coinbase heights** in `rpc_getchaintips.py` and `rpc_invalidateblock.py`, whose
  placeholder height the server refused as `bad-height`.
- **BNG's numbers in place of Core's:** the prune height in `rpc_getblockfrompeer.py` (216, not
  248); the four signing cases of `bitcoin-util-test.json`, regenerated with `bitcoin-tx` for
  `BNG_REPLAY_PROTECTION_FORKID`; the one-epoch, 1008-block regtest interval in
  `rpc_blockchain.py`, `mining_basic.py` and `feature_versionbits_warning.py`; `bad-blk-length`
  for an empty block in `mining_basic.py`; and the byte count `p2p_ibd_stalling.py` waits for,
  computed from the test's own blocks.
- **Sized for BNG's block record:** the perturbed window of `feature_init.py` reaches past the
  355-byte genesis record, and `feature_remove_pruned_files_on_startup.py` counts the 6 files 800
  298-byte blocks leave after pruning.
- **Computed from BNG's regtest chain:** the BIP158 false positive of `rpc_scanblocks.py`, and
  `data/rpc_getblockstats.json`, generated again with `--gen-test-data`.
- **Regtest's assumeutxo hash at height 299** is the block id of `feature_assumeutxo.py`'s chain,
  read from its `dumptxoutset`; the UTXO set is Core's. The test reads that id from the node:
  `feature_assumeutxo.py`, `wallet_assumeutxo.py`.
- **BNG's log line for a refused version**, which names the peer, not the block:
  `feature_cltv.py`, `feature_dersig.py`.
- **Prune heights computed, not pinned.** `rpc_getblockfrompeer.py` derives its three prune
  heights from its blocks' sizes, the 64 KiB `-fastprune` file and the 288 blocks kept below the
  tip, in place of the 216 above.
- **`rpc_dumptxoutset.py`** reads the snapshot's block and UTXO hashes from the node, and pins the
  file's hash that two runs agreed on.
- **`mining_basic.py`** fills BNG's header fields, `nHeight` among them, from the block template.

### The functional suite runs in parallel

- **`SEQUENTIAL_SCRIPTS`.** `test_runner.py` runs every test in parallel except the three that
  share one CTAM server across their nodes or grind on their node's server; the list it replaces
  was justified by the archive server's memory growth. At `-j 8` the suite takes 7 minutes, with
  3.8 GiB resident at its peak ([issue 0020](../../issues/archive/0020-functional-suite-parallel-by-default.md)).
- **No hang in `linearize-data.py`.** A short read is the end of the file; it was taken for a
  missed magic and read again forever. `feature_loadblock.py` passes BNG's regtest magic.
- **A child test gets its port.** `feature_framework_startup_failures.py` stops its CTAM server
  before its child tests start theirs on the same portseed.
- **A node's CTAM server on its command line.** `TestNode.start` passes `-ctamresturl` for the
  network the node starts on, so a test that rewrites `bitcoin.conf` keeps its server:
  `feature_blocksdir.py` passes, and `feature_config_args.py` and `wallet_crosschain.py` reach
  their deferred networks and skip. `start_nodes` connects the nodes already started when a later
  one skips, so shutdown can stop them. Run of 21:50: 246 of 284 pass, 23 skip
  ([issue 0029](../../issues/archive/0029-fix-failures-needing-no-decision.md)).
- **Two tests of what the server keeps** replace the two `trunk_hash` tests of the archive
  server. `ctam_server_restart.py`: the server holds every block it connected across a restart,
  and the node mines on top. `ctam_verifychain.py`: `-ctamverifychain` re-proves the chain against
  the server's own state and against a wiped one, and the chain keeps growing after each cycle
  ([issue 0002](../../issues/archive/0002-port-archive-ctam-tests.md)).

### Open work on a board

- The work plan and `STATUS.md` are replaced by one card per topic on BNG's board,
  [`doc/issues/`](../../issues/kanban.yaml).
- The failures left by the run of 21:50 wait on twelve questions to the user, one card,
  [issue 0032](../../issues/0032-test-questions-for-the-user.md); the large archive tests and
  `mining_mainnet.py` have their own, 0030 and 0031.

### Tests and documents

- **Functional framework on the new routes.** The framework and the block solver talk to the
  seven routes. The solver searches with `POST /mine`, and when the server lacks a parent it walks
  back until `GET /blocks/{hash}/context` answers. The trunk helpers are removed; the network
  identity check keeps only `network_s0_hash` and its fixed vectors (`ed3fb6bc7b`).
- **Test port tracked here.** The per-test port of the functional suite moved from ctam to this
  directory, where it belongs as BNG's work (`8ff7a911de`, `d89f1a5af1`).
- **Documents for the new model.** The predecessor directory is archived. This directory gained
  its architecture pages, the reference page, a short `STATUS.md`, and the test reports
  (`c4840a06db`, `9cc2248271`).

## 2026-11-01

### The node talks to the CTAM server 1.0

One change replaced the archive client (`aecdff113b`).

- **Verifying is connecting.** A header is verified by connecting it to its parent on the server.
  The answer is valid, invalid, or cannot tell, read from the error code. When the server lacks the
  parent, the node connects the missing ancestors in order and asks again.
- **Mining by nonce ranges.** The miner calls `POST /mine` with one nonce range after another, then
  connects the header it gets back like any other.
- **Startup connects what the server lacks.** The node reads the server's tips, takes the highest
  one on its active chain, and connects every header after it.
- **The trunk is gone.** Its chain-following hooks, mutexes, branch cache, chain rebuild and
  generation counter are removed; the commit deletes about 6,300 lines and adds 1,300.
- **The client has seven routes.** `CtamRestClient` covers the seven routes and dispatches on the
  server's error codes.

### The header and the identity

- **Nonce first.** `CBlockHeader` serializes `nNonce` as its first field, so every CTA-XOR call of
  the hash depends on the nonce. The proof of work is CTA-SHA256 applied twice (`aecdff113b`).
- **B_0 is the blob.** Every network sets `ctam_init_b0_with_random_blob_seed = true`, so the state
  before genesis is the seed blob. Regtest's genesis is re-mined against it. The startup check
  compares `network_s0_hash` with the server's `GET /info` (`aecdff113b`).

### One epoch on every network

- **1008 blocks everywhere.** Regtest uses the same one-week, 1008-block epoch as every other
  network, in place of its 4-block retarget. Retargeting stays off by default on regtest, so its
  context stays at $2^{27}$ bits (`aecdff113b`).
- **No resize call.** The first header of an epoch carries the new `nMajorWorkCtxSize`, and the
  server resizes when that header arrives (`aecdff113b`).

### The server is the Rust binary

- **Rust server in tests.** The test bootstrap starts `target/release/ctam` of the ctam checkout,
  or the binary `CTAM_SERVER_BIN` names (`4f9620ac37`).
