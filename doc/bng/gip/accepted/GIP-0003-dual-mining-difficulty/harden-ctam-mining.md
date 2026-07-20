# Harden CTAM mining: enforcement is non-optional

Decision record, 2026-07-18. **Implemented 2026-07-19** — `-ctammining` and the
stateless SHA256d fallback are removed; see "What removal touches" below for the
landed scope. Companion to
[pow-retarget-diff-tests.md](pow-retarget-diff-tests.md), which tracks the test
architecture and the resize-orchestration work this decision depends on.

## Decision

**CTAM proof-of-work enforcement is mandatory on every chain — mainnet, testnet,
testnet4, signet, and regtest.** The `-ctammining=0` mode and the stateless SHA256d
fallback are removed entirely. Every node requires a reachable CTAM backend; there is
exactly one mining path and one validation path.

## Why

`-ctammining` (default `1`) looks like a mining-backend switch, but it actually gates
**consensus validation**:

- `CtamPowValidationEnabled()` ([`src/validation.cpp:97`](../../../../../src/validation.cpp))
  is just `CtamMiningBackend::Enabled()`, i.e. the flag.
- With the flag off, `CheckBlockHeader` falls back to the stateless SHA256d check
  ([`src/validation.cpp:3972`](../../../../../src/validation.cpp)) and
  `ContextualCheckBlockHeader` skips CTAM digest replay entirely
  ([`src/validation.cpp:4245`](../../../../../src/validation.cpp)).
- Block-index reload flips its stateless-PoW recheck on the same flag
  ([`src/node/blockstorage.cpp:119`](../../../../../src/node/blockstorage.cpp)).

Consequences of leaving it in place:

1. **Consensus-split footgun.** Two nodes on the same network with different
   `-ctammining` values enforce *different PoW rules*: a disabled node accepts blocks
   an enabled node rejects, and vice versa. Consensus rules must never hang off a
   node-local runtime flag.
2. **Enforcement rides on a default.** Nothing in the codebase, config, or test
   scripts pins the flag; `run-all-tests.sh` and the functional runner simply inherit
   `GetBoolArg("-ctammining", true)`. A stray `=0` silently weakens validation.
3. **The fallback path rots.** First real exercise of `-ctammining=0` on this branch
   crashed the node at startup (`assert(tip)` in `InvalidChainFound`,
   [`src/validation.cpp:2093`](../../../../../src/validation.cpp)) — an escape hatch
   nobody runs is not a fallback, it is dead code with a landmine.

An intermediate option — keep the flag but honor it only on regtest — was considered
and rejected: it preserves two code paths and two validation semantics forever.
"Does not make sense to run it differently." One path, everywhere.

## What removal touches (all landed 2026-07-19)

- **Arg + backend plumbing**: the `-ctammining` arg
  ([`src/init.cpp:679`](../../../../../src/init.cpp)); `Enabled()` /
  `CtamMiningOptions.enabled` ([`src/node/ctam_miner.{h,cpp}`](../../../../../src/node/ctam_miner.h)).
- **Validation**: drop `CtamPowValidationEnabled()` gating — CTAM replay is always
  required; the stateless SHA256d branch in `CheckBlockHeader` goes away
  ([`src/validation.cpp:97,3972,4237,4245`](../../../../../src/validation.cpp)).
- **Mining**: remove `GenerateLegacySha256dBlock` and the selector branch
  ([`src/rpc/mining.cpp:143,174`](../../../../../src/rpc/mining.cpp)); block
  generation always solves through the daemon.
- **Block-index reload**: `check_stateless_pow` is unconditionally false
  ([`src/node/blockstorage.cpp:119`](../../../../../src/node/blockstorage.cpp)).
- **Tests**: delete the `Enabled()` branches and SHA256d else-paths in
  `src/test/util/setup_common.cpp`, `src/test/util/mining.cpp`,
  `src/test/miner_tests.cpp`, `src/test/validation_block_tests.cpp`,
  `src/test/blockfilter_index_tests.cpp`, and the disabled-mode cases in
  `src/test/bng/ctam_miner_tests.cpp`; drop `-ctammining` from
  `test/functional/ctam_mining_flows.py` and `feature_dual_pow.py`.

## Cost accepted

The C++ unit suite and the functional suite then **require a live CTAM daemon** —
there is no daemon-free test mode. `run-all-tests.sh` already assumes one; the daemon
lifecycle (spawn/reset per suite, per-test hygiene) becomes test-infrastructure
responsibility (open question 6 in
[pow-retarget-diff-tests.md](pow-retarget-diff-tests.md#7-open-questions--feedback-needed)).

## Prerequisites (must land first)

Removal is the *last* step of the agreed build order — forcing CTAM before these are
in place re-breaks the suite:

1. ~~Regtest returns to frozen difficulty by default (`fPowNoRetargeting = true`), with
   retargeting behind the regtest-only `-test=powretargeting` opt-in — keeps generic
   tests at ctx 27 so they never need a daemon resize.~~ **Done 2026-07-19.**
2. ~~Resize orchestration: `AdminResizeContext` binding for `POST /admin/context-size`
   plus callers in `SolveHeader` / `VerifyHeader` / `SyncCtamToActiveChain`, so a
   memory retarget cannot desync node and daemon.~~ **Done 2026-07-19.**
3. ~~The `validation_block_tests` segfault under CTAM
   (`processnewblock_signals_ordering`, near-null dereference) is root-caused and
   fixed — it sits on the always-CTAM path.~~ **Resolved 2026-07-19**: the segfault
   was induced by the (since-reverted) always-on regtest retargeting, not a
   separate CTAM defect; the suite passes under forced CTAM at frozen regtest
   difficulty.
