# Shared test harness — regtest prerequisites, helpers, caveats

Common infrastructure used by every functional test in this directory (both the retarget-cadence
scenarios and the reorg scenarios). Split out of the original `cadence-test.md` so each scenario
doc can link a single source of truth instead of repeating it.

## Regtest prerequisites

- short `week_seconds` and `dual_pow_epoch` override, so `setmocktime` can cross week boundaries;
- short retarget interval (e.g. 4–8 blocks) so a full period fits inside one week
  (`interval × spacing < week_seconds` — required for clean assertions);
- retargeting enabled — the working tree gates this behind `-test=powretargeting`
  ([`pow-retarget-diff-tests.md`](../pow-retarget-diff-tests.md) §7 item 8: upstream-style
  `-test=<option>`, flips both dials together via a single `fPowNoRetargeting`, never
  independently);
- a live CTAM daemon (default `127.0.0.1:8080`) — **all** mining goes through CTAM. Skip the whole
  file with a clear message if unavailable, mirroring
  [`ctam_mining_flows.py`](../../../../../../test/functional/ctam_mining_flows.py). Memory
  retargets change CTAM's required `context_size`, so the test environment must support the
  resize transition; until shrink semantics exist (see
  [`03-reorg-ctam-resync-test.md`](03-reorg-ctam-resync-test.md)), drive any down-adjustment case
  only after an up-adjustment (27 → 29 → 27).

If a knob is missing, `raise SkipTest` naming it — never pass vacuously.

## Shared helpers

```python
class BiweeklyDifficultyTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.extra_args = [[
            "-ctammining=1",
            "-ctamresturl=http://127.0.0.1:8080/",
            "-dualpowepoch=0",
            "-dualpowweekseconds=%d" % WEEK_SECONDS,
            "-dualpowretarget=1",
        ]]

    # --- week parity ---------------------------------------------------------
    def week_of_next_block(self, node):
        """'energy' if nBits may adjust next, 'memory' if nMajorWorkCtxSize may.
        Parity from the PARENT's median time past, never the candidate nTime."""
        mtp = node.getblockheader(node.getbestblockhash())["mediantime"]
        week = 1 + (mtp - DUAL_POW_EPOCH) // WEEK_SECONDS
        return "energy" if week % 2 == 1 else "memory"

    def advance_to_week(self, node, kind):
        """setmocktime forward until week_of_next_block(node) == kind."""

    # --- header readers (existing getblockheader keys) -----------------------
    def energy_target(self, node, h=None):
        return int(self.header(node, h)["bits"], 16)

    def ctx_size(self, node, h=None):
        return int(self.header(node, h)["major_work_ctx_size"])

    def minor_rounds(self, node, h=None):
        return int(self.header(node, h)["minor_work_rounds"])

    # --- controlled mining ---------------------------------------------------
    def mine_period(self, node, n_blocks, per_block_dt):
        """Mine n_blocks, advancing mocktime by per_block_dt before each, so the
        retarget observes a known timespan. Asserts week parity does not flip
        mid-period (regtest knobs must guarantee interval*spacing < week)."""
```

`per_block_dt` controls the retarget outcome. To hit the fast-side clamp use
`per_block_dt = target_spacing // 8` (period runs 8× fast → clamp catches at 4×); slow side:
`target_spacing * 8`. Compute *expected* results from the actual first/last block times read back
via `getblockheader`, not from the intended `per_block_dt` (block-time coercion can shift them —
see Caveats below).

The reorg scenarios additionally need helpers this class doesn't yet have:
`mine_period_prefix` (mine N blocks without the boundary-parity assertion `mine_period` performs —
[scenario 7](07-reorg-partial-period-test.md)), `mine_n_blocks(on_top_of=...)` for building
detached branches, `reoffer_branch_headers` and `ctam_daemon_context_size` for daemon-resync
assertions ([scenario 3](03-reorg-ctam-resync-test.md), [scenario 4](04-reorg-tip-flapping-test.md)),
and `reparent`/`build_next_block`/`expected_next_ctx_size` for hand-built cross-branch headers
([scenario 6](06-reorg-ctx-cross-branch-rejection-test.md)). None of these exist yet; each scenario
doc notes them as new relative to this shared class.

## Caveats

1. **Timing determinism.** The clamps depend on the period's observed timespan (block `nTime`
   deltas). MTP monotonicity or time-coercion can shift individual block times; always compute
   expected values from times read back via RPC.
2. **CTAM is required throughout** — every block is CTAM-mined; these are integration tests, not
   unit tests. Memory retargets additionally exercise the CTAM `context_size` resize path, which
   is itself part of what's being validated.
3. **Exact integers** are better asserted without daemon and timing dependencies — hence the
   optional deterministic mirror,
   [`06-retarget-clamp-math-mirror-test.md`](06-retarget-clamp-math-mirror-test.md).
