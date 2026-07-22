# OUC-001 — tests

Currently-failing functional tests that bottom out in "the branch cannot start at `[p-k]`".
Root-caused in [`broken_tests.md`](../../../../broken_tests.md) § B2; each should go green once
the 0.4.0 branch-rewind API lands.

## Confirmed — reproduced and traced to this cause

- [ ] `wallet_basic` — node3 joins late, receives one 211-header batch, makes exactly two
      `VerifyHeader` calls and fails the second (`CTAM status is missing bng_height`). `k` grows
      with the batch; the trunk never moves during it.
- [ ] `rpc_getchaintips` — nodes partition, each mines its own fork, then reconnect:
      `CTAM trunk height 210 does not match expected BNG height 200`. Here the branch must start
      *off* the trunk, not merely behind it — worth deciding whether that is the same rewind or a
      second capability.

## Same signature, not individually re-run

- [ ] `mempool_resurrect` — `CTAM trunk height 201 does not match expected BNG height 200`
- [ ] `feature_assumeutxo` — `CTAM trunk height 203 does not match expected BNG height 204`
- [ ] `mempool_reorg`
- [ ] `wallet_orphanedreward`
- [ ] `mempool_ephemeral_dust`

## Suspected downstream, unconfirmed

Most of [`broken_tests.md`](../../../../broken_tests.md) bucket B (44 tests, `Block sync timed
out after 60s`) — a node that cannot verify a header batch never syncs, so the timeout is the
symptom rather than the cause. Re-run the bucket after the fix to see what actually falls out.
