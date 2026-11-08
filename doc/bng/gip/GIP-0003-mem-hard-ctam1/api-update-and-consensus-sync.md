# API update and consensus sync — work plan

The node talks to the CTAM server 1.0 ([the node and the CTAM server](architecture/node-and-server.md)),
but the server kept changing after the node's client was written, and neither test suite had been
run against the result. This plan brings the node back in step with the server and with its own
tests, and keeps it there. It works in a loop: run both suites, classify every failure, fix the
cheapest causes first, run again. The tests, their statistics and every run's report are in
[`tests/`](tests/README.md).

## Where the server is

Read from the ctam repository on 2026-11-08:

- `Cargo.toml` says 1.0.0 and the binary answers `ctam 1.0.0`, on the branch
  `feat/ctam-ver-1.0.0` at `0d6629e`. The branch is 50 commits ahead of `main` and carries no
  `1.0.0` tag. The server is not released; the node follows the branch head.
- ctam has one open issue, "At most 16 branches": a `--max-branches` flag, default 16, and a
  refusal for the connect that would open the seventeenth branch, whose code is not chosen yet.
  When it lands the node has a new answer to sort (API-05).
- ctam's last two commits changed the contract the node reads: `47d1130` renamed the context
  route's `address` to `composite_index` and added `header_hex`, and `0d6629e` renamed two fields
  of `GET /info`. The node had followed neither until this plan (API-01, API-02).

## The loop

1. Rebuild both: `cargo build --release` in ctam, `cmake --build build_all_test` here.
2. `tests/tools/run.sh unit`, then `tests/tools/run.sh functional -j 6`.
3. Write the run's report in `tests/reports/`, in the format of its README.
4. Classify every failure ([error classes](tests/error-classes.md)), name its root cause in
   [`tests/causes.md`](tests/causes.md), and price it in `tests/ledger.tsv`.
5. Fix the cheapest open cause, or the one that blocks the most tests, and go to 1.

The functional suite runs most tests one at a time (`PARALLEL_SAFE_SCRIPTS` in
`test/functional/test_runner.py`), so a full run takes hours. Unit fixes are iterated in a second
build directory, `build_iter`, so a functional run's binaries are never rebuilt under it.

## Work items

Ids are permanent; a new item takes the next number in its group.

### API — the client follows the contract

| Id | Item | State |
| --- | --- | --- |
| API-01 | `GET /info`: read `seed_blob_sha256` and `initial_context_size` | done; 47 unit suites and the functional chain cache were blocked on it |
| API-02 | `GET /blocks/{hash}/context`: read `composite_index` | done; 21 unit suites were blocked on it |
| API-03 | `already-mining`: the node gives up the search and reports the server busy, neither valid nor invalid. One server per node stays the topology; no job API and no second server per node. Today `StatusOf` in `src/node/ctam_miner.cpp` sorts it, and `bad-request`, as "cannot tell", like `bad-height` and `bad-width` | decided by the user; to confirm in the mining loop, and each functional report counts `already-mining` |
| API-04 | The context route's `header_hex` is not read | open: the node has no caller for it yet |
| API-05 | The refusal for a seventeenth branch | waits on ctam choosing its code |
| API-06 | Nothing told the node that the contract moved; the suites caught it once they were run | open: run both suites whenever the node follows a new ctam commit |

### SCR — scripts that start the server

| Id | Item | State |
| --- | --- | --- |
| SCR-01 | `run-local-ctam.sh` passed archive flags the 1.0 binary refuses | done: it starts the server through `test/ctam/ctam_server_bootstrap.py`, which gained `--state-dir`, and stops it on SIGTERM as on Ctrl+C |
| SCR-02 | `run-all-tests.sh` starts the server through the same bootstrap; `tests/tools/run.sh` adds the recording | open: one script, or one for people and one for the record? |
| SCR-03 | `PARALLEL_SAFE_SCRIPTS` is justified by the archive server's memory growth | open: measure the 1.0 server's footprint, and widen the list if it holds |

### FIX — test data written before the header change

Part of STATUS "Finish the header identity change".

| Id | Item | State |
| --- | --- | --- |
| FIX-01 | Legacy mainnet blocks are spliced into BNG blocks with the nonce last (`BngBlockVectorFromLegacyBytes`): `bloom_tests`, `merkleblock_tests`, `bench_sanity_check` | done; shown by the unit run of 17:46 |
| FIX-02 | Regtest's assumeutxo block hash at height 110 predates the nonce-first header: `validation_chainstate_tests`, `validation_chainstatemanager_tests` | done; shown by the unit run of 17:46 |
| FIX-03 | Regtest's assumeutxo entries at heights 200 and 299, for the fuzz target and `feature_assumeutxo.py`, are marked stale in `src/kernel/chainparams.cpp` | open: the hashes come from the functional chain, so they are read in the next run |
| FIX-04 | `rpc_getchaintips.py` and `rpc_invalidateblock.py` build a header on a parent with a placeholder coinbase height, and `create_block` takes `nHeight` from it; the server refuses `bad-height` | done in source: the real height |
| FIX-05 | `rpc_getblockfrompeer.py` expects Core's prune height, 248; at BNG's block sizes it is 216 | done in source |
| FIX-06 | `tool_utils.py`: four signing cases of `bitcoin-util-test.json` expect Core's signatures; BNG's sighash commits to `BNG_REPLAY_PROTECTION_FORKID` | done: the four expected outputs regenerated with `bitcoin-tx`; the other 56 cases unchanged |
| FIX-07 | `rpc_blockchain.py`, `mining_basic.py` and `feature_versionbits_warning.py` assume Core's 144-block, or an older 4-block, regtest interval; BNG's is one epoch, 1008 | done in source |
| FIX-08 | `mining_basic.py` expects `high-hash` for an empty block; BNG runs every byte-level check before the CTAM round trip, so it answers `bad-blk-length` | done in source |
| FIX-09 | `p2p_ibd_stalling.py` waits for a byte count of 1023 blocks hard-coded for Core's 80-byte header | done in source: computed from the test's own blocks, and checked to give Core's numbers back at 80 bytes |

### CLI — how the node uses the server

| Id | Item | State |
| --- | --- | --- |
| CLI-01 | `miner_tests/CreateNewBlock_validity` expects `high-hash` for an unsolved template and gets `parent-not-connected` | not the client: the suite runs on mainnet parameters against a regtest server; moved to task 0001 |
| CLI-02 | A header from too far in the future is cached as rejected and refused forever after (STATUS "A header that arrives too early is refused forever"); `feature_block.py` hangs on it | done in source: `ProcessBlockHeader` does not cache a `BLOCK_TIME_FUTURE` rejection |
| CLI-03 | STATUS "The node crashes on a headers message while the CTAM server is unreachable" | already fixed in the tree: `ProcessHeadersMessage` returns whenever the batch was not processed, before `assert(pindexLast)`; the STATUS entry is stale |

### Tasks

Work that spans more than one change has a card on [`tasks/kanban.yaml`](tasks/kanban.yaml):

- [0001 — A CTAM server per network](tasks/0001-ctam-server-per-network.md): the harnesses start
  a server for each network a test runs on; main and testnet3 re-mined. Signet and testnet4, the
  upstream public networks, are deferred to GIP-0008: their tests are skipped, and GIP-0008 has the
  to-do that reactivates them.
- [0002 — Port the CTAM functional tests written for the archive server](tasks/0002-port-archive-ctam-tests.md),
  with `mining_mainnet.py`.
- [0003 — A mutated copy of a block may mark the honest block invalid](tasks/0003-mutated-block-marks-index-failed.md):
  `p2p_invalid_block.py`.
- [0004 — The low-work header prefilter is off on min-difficulty networks](tasks/0004-low-work-header-prefilter.md):
  `p2p_headers_sync_with_minchainwork.py`; a decision.

### FUN — the functional suite

| Id | Item | State |
| --- | --- | --- |
| FUN-01 | The first full functional run against the Rust server | running; see [`tests/functional-tests.md`](tests/functional-tests.md) |
| FUN-02 | The CTAM functional tests written for the archive server import modules that are gone or call archive routes | open: port or delete each, against the architecture pages |

### Consensus

The consensus work is in [`STATUS.md`](STATUS.md) under its own headings: the bugs, "Restate the
consensus rules from first principles", and the presync bounds. This plan orders it after the API
and fixture work: until the client follows the contract, a consensus failure cannot be told apart
from a contract failure. STATUS's "The first header after a memory increase times out" is the one
where the two meet, and a functional test across an epoch boundary is the evidence for it.

## Questions for the user

1. Task 0004: should the low-work header prefilter run on every network, as in Core?
2. SCR-02: one script for everything, or `run-all-tests.sh` for people and `tests/tools/run.sh` for
   the record?
