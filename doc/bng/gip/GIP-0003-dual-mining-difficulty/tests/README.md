# GIP-0003 test scenarios — index

Scenario designs. Each is independently readable and builds on the shared harness in
[`00-shared-test-harness.md`](00-shared-test-harness.md) (regtest prerequisites, the
`BiweeklyDifficultyTest` helper, and known caveats).

Three groups:

- **Retarget** — single-chain behaviour of the two alternating-week dials themselves: clamp math,
  enforcement, carry-forward, cadence.
- **Reorg** — rewind and branch-switch behaviour: what happens to those dials, and to the CTAM
  daemon's live state, across a `DisconnectTip`/`ConnectTip` boundary.
- **P2P header relay** — the prefilter a peer's incoming `headers` batch must pass before any
  per-header work is spent.

> **Coverage status is not tracked here.** It used to be, in an "Implementation" column, and that
> column drifted into direct contradiction with the completion record — it marked all seven reorg
> scenarios unimplemented while another document claimed them covered across `pow_tests.cpp`,
> `feature_dual_pow.py` and `ctam_node_isolation.py`. Resolving that, per scenario, is
> [`../STATUS.md`](../STATUS.md) **T-06**. Until it is resolved, treat neither claim as reliable.
>
> After T-06, coverage belongs in each scenario document's own "Implementation status" section —
> next to the thing it describes — and never in a second table that has to be kept in step.

## Retarget scenarios

| # | Scenario |
|---|---|
| 1 | [Energy week: `nBits` obeys the 4× clamp](01-retarget-energy-adjustment-test.md) |
| 2 | [Memory week: `nMajorWorkCtxSize` obeys `{-1, 0, +1}` exponent steps](02-retarget-memory-adjustment-test.md) |
| 3 | [Memory value enforcement (`bad-ctam-major`)](03-retarget-memory-value-enforcement-test.md) |
| 4 | [Carry-forward: the frozen dial is byte-identical to the parent's](04-retarget-carry-forward-test.md) |
| 5 | [Cadence: adjustments fire only at their own week's boundaries](05-retarget-cadence-boundary-test.md) |
| 6 | [Deterministic C++ mirror of the clamp math](06-retarget-clamp-math-mirror-test.md) |

## Reorg scenarios

| # | Scenario |
|---|---|
| 1 | [Competing branches disagree on week parity at the same height](01-reorg-branch-parity-divergence-test.md) |
| 2 | [Deep operational rewind across multiple periods](02-reorg-deep-rewind-test.md) |
| 3 | [CTAM `context_size` resync across a reorg](03-reorg-ctam-resync-test.md) |
| 4 | [Repeated tip flapping across a retarget boundary](04-reorg-tip-flapping-test.md) |
| 5 | [Two real nodes, two real CTAM daemons, a real network reorg](05-reorg-multinode-competing-miners-test.md) |
| 6 | [Header valid on one branch, rejected on another](06-reorg-ctx-cross-branch-rejection-test.md) — **the design is stale**: it asserts chainwork stays `nBits`-only, which was reversed on 2026-08-02. Rewrite to assert the doubling ([`../STATUS.md`](../STATUS.md) T-03) |
| 7 | [Reorg forks mid-retarget-window, not on a clean boundary](07-reorg-partial-period-test.md) |

## P2P header relay scenarios

| # | Scenario |
|---|---|
| 1 | [Bad energy and/or bad memory difficulty headers must be filtered](01-p2p-mismatched-difficulty-headers-test.md) |

## Invariant tests the architecture depends on

Not scenario-shaped, but load-bearing — these are what keep the trunk-write and orchestration rules
true as the code changes. Open items in [`../STATUS.md`](../STATUS.md):

- validating headers never moves the trunk or the live context size, **including a side-chain header
  at a different `nMajorWorkCtxSize` than the tip's**;
- a commit landing mid-verify produces a typed `409 tip-mismatch` and a retry, never a torn result;
- verification during an active mining job neither cancels it nor returns `409 mining-job-running`
  (**O-04**);
- a non-mining node's trunk tracks the tip across connect, disconnect and reorg (**O-05**);
- a route test that fails if verification regains a trunk call — asserting trunk *state* is unchanged
  is weaker, since a call that mutates and restores would pass (**O-02**).

## Also in this directory

- [`header-change-playbook-aka-broken-tests.md`](header-change-playbook-aka-broken-tests.md) —
  **read this before changing the header or the digest.** The same failure groups recur every time;
  it exists so they are not re-diagnosed from scratch.
- [`functional-suite-tracker.md`](functional-suite-tracker.md) — live state of the Python
  functional suite after the block-id change: how to run it, what has been fixed, and the
  categories still open. The playbook holds the patterns; this holds the per-test state.
- [`ctam-1-test-port.md`](ctam-1-test-port.md) — porting every test written against the archive
  ctam server to ctam 1.0: the per-test verdicts, what is done, and the open questions; its brief
  for an agent is [`ctam-1-test-port.prompt.md`](ctam-1-test-port.prompt.md).
- [`history.md`](history.md) — the working record of how the suite got here: what the first
  GIP-0003 test runs uncovered, the root-cause chain, and the decisions that came out of it.
- [`fixes/`](fixes/cpp-unit-tests.md) — bug records from landing the CTAM daemon provisioning.

## Other CTAM/mining tests in the tree

Broader than any single scenario:

- [`test/functional/ctam_mining_flows.py`](../../../../../test/functional/ctam_mining_flows.py) —
  end-to-end CTAM REST mining lifecycle; the base class `feature_dual_pow.py` builds on, and the one
  deliberate shared-daemon exception.
- [`test/functional/ctam_node_isolation.py`](../../../../../test/functional/ctam_node_isolation.py) —
  per-node daemon isolation, retained lineages, producer-barrier repair, competing-fork pivot.
- [`test/functional/interface_ctam_rest_mining.py`](../../../../../test/functional/interface_ctam_rest_mining.py) —
  the CTAM REST interface surface.

## Related

- [`../rationale/decisions.md`](../rationale/decisions.md) — the decision record.
- [`../spec/06-header-validation.md`](../spec/06-header-validation.md) — the "each header is
  validated against its own parent" rule that motivates every reorg scenario.
