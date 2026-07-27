# OUC-002 — tests

Candidates, **not yet confirmed** to exercise this path — needs a read-through before they are
treated as coverage.

- [ ] `feature_reindex`, `feature_reindex_init`, `wallet_reindex` — rebuild the chain from disk
      with CTAM cold, which is exactly the N-blocks-no-trunk shape. All three currently fail with
      `not(0 == N)` ([`broken_tests.md`](../../../../broken_tests.md) bucket Z).
- [ ] `feature_assumeutxo` / `wallet_assumeutxo` — trunk has to reach a snapshot base height it
      did not walk to.
- [ ] A direct performance test: measure `ReplayAndCommitRun` against a one-branch fast-forward
      over the same run. Does not exist yet.

## Not yet covered anywhere

- [ ] A run reaches an epoch boundary, commits the constant-size segment, applies the resize,
      and resumes on a new branch at the new size. Also assert that trying to continue the old
      branch with the new difficulty fails `422`.
- [ ] Interrupted fast-forward: kill the node mid-run and assert the trunk is unmoved rather than
      partially advanced (§ iii).
