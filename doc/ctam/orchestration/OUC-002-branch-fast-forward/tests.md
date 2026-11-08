# OUC-002 — tests

Candidates, **not yet confirmed** to exercise this path — needs a read-through before they are
treated as coverage.

- [ ] `feature_reindex`, `feature_reindex_init`, `wallet_reindex` — rebuild the chain from disk
      with CTAM cold, which is exactly the N-blocks-no-trunk shape. All three currently fail with
      `not(0 == N)` ([`broken_tests.md`](../../../gip/archived/GIP-0003-dual-mining-difficulty/tests/header-change-playbook-aka-broken-tests.md) bucket Z).
- [ ] `feature_assumeutxo` / `wallet_assumeutxo` — trunk has to reach a snapshot base height it
      did not walk to.
- [ ] A direct performance test: measure `ReplayAndCommitRun` at the current segment size against
      a per-block commit loop over the same run, to price what segmenting actually buys. Does not
      exist yet.

`src/test/bng/ctam_miner_tests.cpp` does cover the segmentation logic itself — segment breaks at
the epoch runway and at the granular tip tail, and shrink-then-regrow in checkpoint order. What
is missing below is the end-to-end behaviour against a live daemon.

## Not yet covered anywhere

- [ ] A run reaches an epoch boundary, commits the constant-size segment, applies the resize,
      and resumes on a new branch at the new size. Also assert that trying to continue the old
      branch with the new difficulty fails `422`.
- [ ] The transition-consumption guard: a run whose resize is *not* consumed by its own segment's
      checkpoint commit must fail loudly, and a second resize stacked onto an unattached
      transition must be refused. Both are asserted in `ReplayAndCommitRun` today with no test
      behind them.
- [ ] Interrupted fast-forward: kill the node mid-run and assert the trunk is unmoved rather than
      partially advanced (§ iii).
