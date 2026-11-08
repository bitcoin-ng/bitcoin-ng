# GIP-0003 on the CTAM server 1.0 — open work

What is still open from the predecessor's tracker,
[`../GIP-0003-dual-mining-difficulty/STATUS.md`](../GIP-0003-dual-mining-difficulty/STATUS.md),
read item by item against the tree on `feat/GIP-0003-mem-hard-ctam1` (`d89f1a5af1`). Ids are the
predecessor's and stay permanent; the full text of each item is there.

Three groups:

- **Open** — still open under the CTAM server 1.0.
- **Landed** — done in the tree, not yet moved to the ChangeLog.
- **Not applicable** — the item exists only because of the archive server's trunk, branches,
  rewinds or rebuild, and that code is gone.

---

## Open

### Consensus

| Id | Item | Note |
| --- | --- | --- |
| C-01 | Restate the consensus rules from first principles | unchanged |
| C-02 | A pinned memory dial still consumes its retarget boundary | unchanged |
| C-03 | Confirm nothing re-checks genesis proof-of-work | the startup handshake now compares the genesis hash the server derives (`CheckCtamGenesis`, `src/init.cpp:1356`); the other paths still need enumerating |
| C-04 | A future-timestamp header is blacklisted permanently | unchanged; `time-too-new` at `src/validation.cpp:4315` |

### Hashing and identity

| Id | Item | Note |
| --- | --- | --- |
| H-01 | Audit the identity change against the tree | unchanged |
| H-02 | The byte-order regression vectors | the solver side is `test/functional/test_framework/ctam_block_solver.py`, rewritten in `ed3fb6bc7b`; confirm the vectors are pinned in both places |
| H-03 | Regenerate caches and hard-coded hashes | prerequisite for T-01 |

### CTAM architecture

| Id | Item | Note |
| --- | --- | --- |
| X-05 | assumeutxo background chainstate | the premise was `POST /admin/state/load`, which is gone; decide again whether a background chainstate needs anything beyond connecting its headers |
| X-08 | The resize seed blob is pinned to the network | regtest's handshake refuses a foreign blob (`src/test/bng/ctam_initial_state_tests.cpp`); confirm the other networks |

### Orchestration

| Id | Item | Note |
| --- | --- | --- |
| O-08 | A fork inside a block file is not rebuilt | the rebuild it describes is gone; a reindex now connects each imported header; check whether a stale branch in a block file is connected or dropped |
| O-09 | A node can refuse to restart on its own chain after a reindex | the rewind mechanism it suspected is gone; close only after `wallet_basic.py` reindexes and restarts cleanly |
| O-10 | `submitheader` on a just-mined block has no verification lineage | re-check with the functional run; `rpc_blockchain.py` is one of the tests it named |

### Locking

| Id | Item | Note |
| --- | --- | --- |
| L-05 | The CTAM round-trip under `cs_main` | `CheckCtamProofOfWork` still requires `cs_main` (`src/validation.cpp:128`), and lineage repair runs inside it |
| L-06 | Annotate the verify path | unchanged |
| L-07 | Measure before touching lock scope | standing rule |

### P2P and anti-DoS

| Id | Item | Note |
| --- | --- | --- |
| P-01 | Reachable `assert(pindexLast)` on a CTAM cannot-tell | the assert is at `src/net_processing.cpp:2856` |
| P-02 | The memory dial is unconstrained during presync | unchanged |
| P-03 | Presync discards the data to derive the real schedule | unchanged |
| P-04 | PRESYNC work gate | its premise, a branch that cannot replay across a size change, was the archive server's; the CTAM server 1.0 connects across one; decide again |
| P-05 | Fast-forward instance bundle | conditional on P-04 |
| P-06 | Two `fCheckPOW` parameters | unchanged |
| P-07 | Does the claimed-height prefilter earn its complexity? | unchanged |
| P-08 | Should the CTAM call move into the early gate? | the call is now a connect, not a replay; the question stands |

### Tests and harness

| Id | Item | Note |
| --- | --- | --- |
| T-01 | The functional suite has not been re-run since the header change | a full run against the Rust server is the evidence that closes it |
| T-02 | Chainwork unit assertions invalidated by pricing both dials | unchanged |
| T-03 | Reorg scenario 6 asserts the retired chainwork rule | unchanged |
| T-04 | `feature_dual_pow.py` phase C can observe chainwork accrual | the test also still assumes 4-block retargets (`RETARGET_INTERVAL = 4`), against regtest's one-week timespan (`src/kernel/chainparams.cpp:602`) |
| T-05 | No negative-direction coverage for `-ctamverifychain` | `-ctamverifychain` is now reset and reconnect; a divergence is a digest mismatch on reconnect |
| T-06 | Reconcile the scenario status columns | unchanged |
| T-07 | `wallet_tests` CTAM timeout flake | unchanged |
| T-08 | Confirm the regtest bech32 HRP fix | unchanged |
| T-12 | A known-failing test that starts passing produces no signal | unchanged |
| T-13 | The functional suite against the CTAM server 1.0 | the framework and solver were ported in `ed3fb6bc7b`; the per-test work is [`../GIP-0003-dual-mining-difficulty/tests/0009-bng-functional-tests.md`](../GIP-0003-dual-mining-difficulty/tests/0009-bng-functional-tests.md) |

### Documentation

| Id | Item | Note |
| --- | --- | --- |
| D-01 | Cross-reference sweep after the restructure | now also between the predecessor and this directory |
| D-04 | `doc/ctam/` and `CLAUDE.md` follow ctam 1.0 | the API copy is being replaced; the orchestration records and the trunk words in `CLAUDE.md` remain |

## Landed

In the tree; each moves to the ChangeLog when it is recorded there.

| Id | Item | Where |
| --- | --- | --- |
| H-04 | The nonce comes first in the header | `src/primitives/block.h`, `SERIALIZE_METHODS` |
| X-12 | The bootstrap starts the ctam 1.0 server | `test/ctam/ctam_server_bootstrap.py`, now the Rust binary first (`4f9620ac37`) |
| X-13 | `CtamRestClient` on the seven routes | `src/crypto/ctam_client.h` |
| X-14 | One epoch length on every network | `src/kernel/chainparams.cpp:602-618` |
| O-11 | Verify a header by connecting it | `src/node/ctam_miner.cpp` |
| O-12 | Mine by nonce ranges | `src/node/ctam_miner.cpp` |
| O-13 | Start by connecting what the CTAM server lacks | `src/node/ctam_sync.cpp`, `src/init.cpp` |

## Not applicable under the CTAM server 1.0

The trunk symbols these items name (`g_ctam_tip_generation`, `GetCtamTrunkMutex`,
`CtamTrunkMatchesBlock`, `CtamChainRebuild` and the rest) no longer occur outside the tests.

| Id | Item | Why |
| --- | --- | --- |
| X-02 | Bounded reset fallback | no rewind window, nothing to reset to |
| X-03 | `max_backing_drift_bits` 2 → 0 | no backing kept across a shrink on the node's side |
| X-04 | Journal representation compaction | the journal is the server's own, measured in ctam |
| X-06 | Rename the tip preconditions | no tip preconditions on any route |
| X-07 | Adopt `trunk_hash` | no trunk; the handshake keeps only `network_s0_hash` |
| X-08c | Cross-node agreement of `trunk_hash` | no `trunk_hash` |
| X-09 | `g_ctam_tip_generation` may be redundant | removed |
| X-10 | Price the per-block fast-forward cadence | no fast-forward |
| X-11 | Run endpoint: N commits, one save | no commits |
| O-01 | The trunk-position fast path | no trunk position |
| O-02 | Pin the single-writer invariant | the node writes no server state but blocks |
| O-03 | Ordered transition intent queue | the chain-following hooks are removed |
| O-04 | Verification must not disturb a mining job | no jobs; a search is one request |
| O-05 | A non-mining node's trunk tracks the tip | no trunk |
| O-06 | The chain-rebuild procedure | its code is removed; a reindex connects each header |
| O-07 | The import runs outside CTAM coordination | no coordination to run outside of |
| L-01 | Cheap mutators take the generation mutex | the mutators are removed |
| L-02 | Fail fast during long realignments | no realignment |
| L-03 | Make a surviving `TRUNK_MOVED` loud | no `TRUNK_MOVED` |
| L-04 | One daemon per node, one controller per daemon | the rule's reason was the trunk; one server may serve several nodes (ctam's CTAM-0009, Security Considerations) |
| L-08 | Re-check the locking tooling's false positives | the annotated code is removed |
| T-09 | Unit coverage for the chain rebuild | the rebuild and its tests are removed |
| T-10 | A size change inside a rebuild | no rebuild |
| T-11 | Re-audit the functional suite against `trunk_hash` | no `trunk_hash` to audit against |
| D-02 | `doc/ctam/integration.md` gap analysis | describes the archive client |
| D-03 | Status lines in `doc/ctam/` | describe the archive client; goes with D-04 |
