# Reorg scenario 6 — a header's ctx is pinned to its own branch, and chainwork stays nBits-only

`nMajorWorkCtxSize` is not a soft memory-cost hint. `ContextualCheckBlockHeader`
([`src/validation.cpp:4231`](../../../../../../src/validation.cpp#L4231)) rejects any header where
`block.nMajorWorkCtxSize != GetNextCtamMajor(pindexPrev, consensusParams)`, computed from *that
header's own parent* — structurally identical to the `nBits` check immediately above it
(`bad-diffbits` / `bad-ctam-major`, same function, no gap between them:
[`src/validation.cpp:4228`](../../../../../../src/validation.cpp#L4228)). Every header on every
valid branch carries exactly one correct ctx value for its position, dictated by consensus, not
chosen by the miner. This scenario has two parts that build on that fact.

## Part A — a header valid on one branch must be rejected on another

[`ContextualCheckBlockHeader.md`](../ContextualCheckBlockHeader.md) §"Branch and reorg behavior"
requires this ("each header is checked against its own parent history") and lists it under "Test
requirements" ("side branches are evaluated from their own parents"), but no test exercises the
*rejection* path specifically for ctx — [scenario 1](01-reorg-branch-parity-divergence-test.md)
tests that two branches independently compute correct-for-themselves values; this tests that
cross-wiring one branch's header onto the other branch's parent is caught.

### Setup

```text
common prefix ── F
                 │
                 ├── branch A: parent MTP → energy week at H → ctx UNCHANGED (27), valid header h_A
                 └── branch B: parent MTP → memory week at H  → ctx retargets (29), valid header h_B

Take h_A (valid on A, ctx=27) and submit it as if extending B's tip (which expects ctx=29).
```

### Pseudocode

```python
class ReorgCtxCrossBranchRejectionTest(BiweeklyDifficultyTest):
    def run_test(self):
        node = self.nodes[0]
        fork_hash = node.getbestblockhash()

        # Branch A: energy week at H, ctx carries forward unchanged.
        self.advance_to_week(node, "energy")
        h_A = self.build_next_block(node)          # NOT submitted yet
        assert_equal(h_A.nMajorWorkCtxSize, 27)

        # Rewind, build branch B: memory week at the same nominal H, ctx retargets.
        node.invalidateblock(node.getblockhash(
            node.getblockheader(fork_hash)["height"] + 1))
        self.advance_to_week(node, "memory")
        self.mine_period(node, INTERVAL, SPACING // 8)   # push ctx up
        b_tip = node.getbestblockhash()
        expected_b_ctx = self.expected_next_ctx_size(node)   # GetNextCtamMajor off B's tip
        assert_not_equal(h_A.nMajorWorkCtxSize, expected_b_ctx)

        # Replay A's valid header, re-parented onto B's tip, without touching
        # anything but prevhash/height-implicit fields.
        h_A_on_B = self.reparent(h_A, new_prev=b_tip)
        assert_raises_rpc_error(-25, "bad-ctam-major",
                                 node.submitblock, h_A_on_B.serialize().hex())

        # Confirm this is caught before any CTAM daemon round-trip: the
        # daemon's context_size / job counters must not move as a result of
        # this submission (validation.cpp orders the ctam-major check before
        # CheckCtamProofOfWork, src/validation.cpp:4231 vs 4235).
        assert_equal(self.ctam_daemon_call_count_before, self.ctam_daemon_call_count_after)
```

The last assertion matters operationally: a malicious wrong-ctx header must be rejected by pure
consensus arithmetic, not by asking the daemon to attempt (and fail) a resize/verify. Confirming
the call count is flat is cheap insurance against that ordering regressing silently.

## Part B — chain selection stays nBits-only (and why that's safe)

[`plan.md`](../plan.md) §5 open item 3 leaves this explicitly undecided: *"Chainwork weighting —
chainwork derives from `nBits` today; should a larger `nMajorWorkCtxSize` also weight
`GetBlockProof`? ... decide before any mainnet activation."* This part of the test doesn't resolve
that question — it pins *today's* behavior (`GetBlockProof`, [`src/chain.cpp:126-139`](../../../../../../src/chain.cpp#L126-L139),
reads only `nBits`) so a change to that behavior is a deliberate, visible decision rather than a
silent drift.

This is safe precisely *because* of Part A: every header's ctx is pinned to one correct value per
branch by validity, not a free/gameable parameter, so there's no way to "buy" extra chain
preference by manipulating ctx — the enforcement point is per-header at connect time, not at
fork-choice time.

### Setup

Two branches, equal height, engineered so cumulative `nBits`-derived work is equal but final ctx
differs:

- Give both branches the **same energy-week timestamp recipe** at every energy-week boundary
  (identical `nBits` trajectory is a mechanical consequence, since a memory-week boundary is a
  hard no-op for `nBits` — [`src/pow.cpp:72-74`](../../../../../../src/pow.cpp#L72-L74) returns
  `pindexLast->nBits` unconditionally regardless of that period's timespan).
- Give the two branches **different memory-week timestamp recipes**: branch A stays on-schedule at
  its memory-week boundaries (delta 0, ctx unchanged), branch B runs fast (delta +2 per boundary,
  ctx climbs). An energy-week boundary is symmetrically a hard no-op for ctx
  ([`src/pow.cpp:111,115`](../../../../../../src/pow.cpp#L111-L115)), so this doesn't perturb `nBits`.

### Pseudocode

```python
    def test_chainwork_ignores_ctx(self):
        node = self.nodes[0]
        # ... construct branch A (memory weeks on-schedule) and branch B
        # (memory weeks fast) with identical energy-week recipes, as above ...

        work_a = node.getblockheader(a_tip)["chainwork"]
        work_b = node.getblockheader(b_tip)["chainwork"]
        ctx_a, ctx_b = self.ctx_size(node, a_tip), self.ctx_size(node, b_tip)

        assert_equal(work_a, work_b)      # equal nBits-work
        assert_not_equal(ctx_a, ctx_b)    # different ctx history

        # Whichever tip wins the ordinary tie-break (first-seen / height) is
        # decided WITHOUT reference to ctx.
```

## Caveats

- Part B's equal-work construction is fiddly to engineer exactly (see the derivation worked
  through in conversation before this doc was written); if the same-energy-recipe / different-
  memory-recipe approach proves brittle in practice, an approximate version (assert chainwork
  within a small tolerance, or assert the comparison function itself never reads
  `nMajorWorkCtxSize` by code inspection + a coarser behavioral check) is an acceptable fallback —
  don't let exact-equality engineering block landing the test.
- Part B pins current, *not necessarily final*, behavior. If plan.md open item 3 is resolved by
  making ctx weight chainwork, this test must change with it — link back to this doc from that
  future change so it isn't a silent regression.

## Success criteria

- A header valid on one branch is rejected with `bad-ctam-major` when connected to a competing
  branch's tip, and the rejection happens without any CTAM daemon call.
- Two equal-`nBits`-work branches with different ctx histories report identical `chainwork`, and
  ordinary tie-break rules (not ctx) decide which tip is active.
