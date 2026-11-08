# Port BNG's test suites from the archive server to ctam 1.0

Status: doing
Related: ctam's `doc/proposals/CTAM-0009/README.md` (its Test Plan), ctam's
`doc/api/README.md`, [STATUS.md](../STATUS.md) T-01, H-03 and T-13,
[the ctam 1.0 client](../architecture/17-ctam-1-client.md),
[the functional suite tracker](functional-suite-tracker.md)
Prompt: [ctam-1-test-port.prompt.md](ctam-1-test-port.prompt.md)

BNG's C++ was ported to ctam 1.0 and its fourteen CTAM unit suites pass
against the Rust server. Its Python functional suite was not ported: it still
speaks the archive server's trunk, and it could not even start. This document
ports every test that was written against the archive, deletes the ones whose
property only existed for the trunk, and records BNG's first green functional
run since the header change.

Everything below was read from this repository at commit `aecdff113b` on
2026-11-08; paths are relative to its root. ctam is the sibling repository
`/Users/yy/code/bitcoin-ng/ctam`.

**Progress.** `ed3fb6bc7b` ported the framework and the block solver: the
trunk helpers are gone, `assert_ctam_at_genesis` reads `GET /info` and
`GET /blocks`, the solver searches with `POST /mine`, and
`ctam_trunk_identity.py` became `ctam_network_identity.py`. The framework
imports again. The two subsections below describe the tree before it.

## Where things stand

### The suite cannot start

- `test/functional/test_framework/test_framework.py` imports `ctam_status`
  from `test/ctam/ctam_server_bootstrap.py`, which no longer defines it.
  Importing the framework raises `ImportError`, so every functional test
  fails, ctam-related or not, and so does `test_runner.py --help`.
  `ctam_node_isolation.py` also imports `ctam_cta_sha256`, which is gone too.
- Behind the import, `test_framework/ctam_block_solver.py` (717 lines) speaks
  only archive routes: `GET /status`, `POST /branches`, branch rewind and
  delete, `POST /crypto/cta_sha256` with `keep_branch`, and mining jobs
  (`POST /mining`, poll, stop). It also keeps `NONCE_OFFSET = 115`, while the
  header now has the nonce at offset 0 (`src/primitives/block.h`). About 34
  test files reach it through `CBlock.solve()`, and about 36 through
  `hash_hex` and `hash_int` (`test_framework/messages.py`).
- The setup path itself is clean once the import is fixed: Python only waits
  on `GET /health`, and the node does its own `GET /info` handshake.
- Two bootstraps exist. This branch's bootstrap starts the Python prototype.
  The side branch `feat/GIP-0003-ctam-rust-bootstrap` (commit `4f9620ac37`,
  worktree `bng-feature-GIP-0003-ctam-rust`) starts `target/release/ctam` or
  the binary `CTAM_SERVER_BIN` names.

### What is already right

- `test_framework/messages.py` serializes `CBlockHeader` with `nNonce` first,
  119 bytes, matching `src/primitives/block.h`.
- No C++ unit test references a removed symbol;
  `src/test/bng/ctam_chain_rebuild_tests.cpp` was deleted with its code.
- `test/ctam/ctam_server_bootstrap.py` passes the 1.0 flags.

### Per test

| Test | Lines | Archive use | Verdict |
| --- | --- | --- | --- |
| `ctam_chained_trunk_hash.py` | 523 | `trunk_hash` chain, checkpoint, rewind depth, state save | delete |
| `ctam_cross_node_trunk_identity.py` | 143 | `trunk_hash` per node | rewrite: same block, same `GET /blocks/{hash}/context` on both servers |
| `ctam_mining_flows.py` | 474 | its own archive client, commit, reset bodies, `/health["test"]`, an old-order fixture | rewrite: genesis flow, refusals, no fallback without ctam |
| `ctam_node_isolation.py` | 296 | `keep_branch`, `branch_count`, the deleted producer barrier | rewrite: config and process levels stay; a node's blocks are on its own server only |
| `ctam_reindex_state_identity.py` | 118 | `trunk_hash` | rewrite: ids survive `-reindex`, every block's context answers |
| `ctam_restart_coordination.py` | 483 | `state_in_sync`, rewind depth, persisted height, a log line no longer in `src/` | rewrite: restart, crash, wipe, both down, ordering, no server; drop rewind, in-sync and server-ahead |
| `feature_dual_pow.py` | 393 | base class resets the trunk; phases C, E, F, G read status fields | rewrite per phase, see below |
| `interface_ctam_rest_mining.py` | 311 | the whole archive REST contract | rewrite against the seven routes and their codes |
| `mining_template_verification.py` | 314 | none directly; uses the solver | keep once the solver is ported |
| `p2p_header_height_claims.py` | 176 | none | keep |

`feature_dual_pow.py` assumes regtest retargets every 4 blocks
(`RETARGET_INTERVAL = 4`, `DUAL_POW_WEEK_SECONDS = 4800`), but regtest's
chain parameters now have a one-week timespan, 1008 blocks per interval, as
CTAM-0009 section 7 requires. Phases A and B therefore need 1008-block
periods, phase D is RPC-only and keeps, phase C reads the tip's context, the
pending-resize and runway assertions of E and F go, and phase G becomes reset
and reconnect. That contradicts CTAM-0009's "phases A, B, D as they are".

Also touched: `feature_block.py` and `p2p_invalid_messages.py` use the
solver's helpers; `tool_signet_miner.py` greps the trunk in comments only.
`test_framework/ctam_trunk_identity.py` keeps `compute_ctam_s0` and drops the
`trunk_hash` comparison. `test_framework.py` has `ctam_status`,
`ctam_trunk_hash` and `assert_ctam_initial_state` to delete, and
`assert_ctam_at_genesis` to rewrite on `GET /info` and `GET /blocks`.

### Outside the functional suite

- The chain cache is 199 blocks, below the first 1008-block boundary;
  CTAM-0009 section 7 grows it past one boundary where a test needs one.
  Each node's server starts on a copy of the cache server's snapshots.
- `run-local-ctam.sh` starts ctam with archive flags (`--serve rest
  --state-path`), which the 1.0 binary rejects; CTAM-0009 calls it unchanged.
- C++ coverage CTAM-0009 asks for and BNG lacks: lineage repair at an epoch
  boundary, and the four startup-selection cases.
- Docs describing the trunk: `doc/ctam/**` (the 0.7.2 API copy and the
  orchestration records OUC-001 to OUC-005), and several test designs under
  `doc/bng/gip/GIP-0003-dual-mining-difficulty/tests/`.
- STATUS items: T-01 and H-03 wait on this run; T-13 is this work; T-09 and
  T-10 cite the deleted rebuild; T-11 is a `trunk_hash` re-audit with nothing
  left to audit.

## Done when

- `./run-all-tests.sh functional-python-tests` runs on the Rust server, every
  test in `test_runner.py` passes or is removed with a reason, and the run's
  time and result are recorded here and as BNG's T-01.
- `./run-all-tests.sh cpp-unit-tests` still passes; the two missing C++ cases
  exist.
- No file under `test/` calls an archive route or reads an archive field.
- Every test changed, kept or deleted is listed here with its reason.

## Questions for the user

1. Delete `ctam_chained_trunk_hash.py` outright, or keep a renamed test of
   the network identity alone?
2. `feature_dual_pow.py` phases A and B at real 1008-block periods: run them
   in full, mine through them with mock time, or move the file out of the
   extended set?
3. `doc/ctam/**` and the trunk test designs: replace, archive with a banner,
   or leave for a later pass?
