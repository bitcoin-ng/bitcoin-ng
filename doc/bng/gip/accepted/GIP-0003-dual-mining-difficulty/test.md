# GIP-0003 — Biweekly Difficulty Adjustment: Test Plan

Python functional/integration tests for the two adjustment cases in [plan.md](plan.md):

- **Case A — energy week (odd):** `nBits` retargets via the inherited Bitcoin Core algorithm.
- **Case B — memory week (even):** `nMajorWorkCtxSize` retargets; `nMinorWorkRounds` stays `16`.

Every block, in both cases, is mined and validated identically (`csha256` via CTAM against the
`nBits` target). The tests do not switch algorithms — they only observe which of the two header
values moves, when, and by how much.

The single most important property:

> **Both adjustments obey Bitcoin Core's jump limit** — the `[timespan/4, timespan*4]` clamp in
> `CalculateNextWorkRequired` (`src/pow.cpp:86`), i.e. at most a 4× difficulty move per period.
> For `nBits` that is the clamp verbatim; for `nMajorWorkCtxSize` (a base-2 exponent) it is the
> same bound expressed as **±2 exponent steps**, with floor `27`.

Per case, assert:

1. Blocks too fast → difficulty up, clamped at the 4× bound (energy: target divided by ≤4;
   memory: `+2` steps max).
2. Blocks too slow → difficulty down, clamped at the 4× bound (energy: target ×≤4 up to
   `powLimit`; memory: `-2` steps max, never below `27`).
3. On-target timing → ~no change.
4. **Carry-forward:** the value that is *not* scheduled this week is byte-identical to the
   parent's, across every retarget.
5. **Cadence:** `nBits` recomputes only at period boundaries in odd weeks; `nMajorWorkCtxSize`
   only at period boundaries in even weeks; parity comes from the parent's median time past.

## Starting point in the current code

- `nBits` already retargets and is enforced (`bad-diffbits`, `src/validation.cpp:4236`); Case A
  mostly guards existing behaviour plus the new week gating.
- `nMajorWorkCtxSize` is hardcoded to `27` in the template (`src/node/miner.cpp:183`) and only
  floor-checked in validation (`src/validation.cpp:3960`) — no expected-value check exists.
  Case B and B-neg are the genuinely new coverage: they must fail against today's code and pass
  only once the retarget and its enforcement land.

## Test files

| File | Cases |
|---|---|
| `test/functional/feature_biweekly_difficulty.py` | A + B + B-neg + carry-forward + cadence |
| (optional) `src/test/biweekly_difficulty_tests.cpp` | Deterministic C++ mirror of the clamp math |

## Regtest prerequisites

The functional test needs the regtest knobs from plan.md §3:

- short `week_seconds` and `dual_pow_epoch` override, so `setmocktime` can cross week boundaries;
- short retarget interval (e.g. 4–8 blocks) so a full period fits inside one week
  (`interval × spacing < week_seconds` — required for clean assertions);
- retargeting enabled (`fPowNoRetargeting = false` variant);
- a live CTAM daemon (default `127.0.0.1:8080`) — **all** mining goes through CTAM. Skip the whole
  file with a clear message if unavailable, mirroring `ctam_mining_flows.py`. Note that memory
  retargets change CTAM's required `context_size`, so the test environment must support the resize
  transition (plan.md §5 item 2); until shrink semantics exist, drive the down-adjustment case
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
see Caveats).

## Case A — energy week: `nBits` obeys the 4× clamp

```python
def test_energy_adjustment(self):
    node = self.nodes[0]
    self.advance_to_week(node, "energy")

    # on-target period → ~unchanged
    t0 = self.energy_target(node)
    self.mine_period(node, INTERVAL, SPACING)
    assert_approx(self.energy_target(node), t0, rel=0.05)

    # 8x too fast → difficulty up, target clamped to exactly before//4
    before = self.energy_target(node)
    self.advance_to_week(node, "energy")
    self.mine_period(node, INTERVAL, SPACING // 8)
    assert_equal(self.energy_target(node), max(before // 4, MIN_TARGET))

    # 8x too slow → difficulty down, target clamped to exactly before*4
    before = self.energy_target(node)
    self.advance_to_week(node, "energy")
    self.mine_period(node, INTERVAL, SPACING * 8)
    assert_equal(self.energy_target(node), min(before * 4, POW_LIMIT))
```

The exact `before // 4` / `before * 4` results are the image of `nActualTimespan` pinned to
`nPowTargetTimespan/4` / `*4` — the proof this is Bitcoin Core's rule, unmodified.

## Case B — memory week: `nMajorWorkCtxSize` obeys the same bound as ±2 exponent steps

```python
def test_memory_adjustment(self):
    node = self.nodes[0]
    self.advance_to_week(node, "memory")

    # on-target period → unchanged
    c0 = self.ctx_size(node)
    self.mine_period(node, INTERVAL, SPACING)
    assert_equal(self.ctx_size(node), c0)

    # 8x too fast → +2 steps exactly (4x difficulty == +2 in the exponent)
    before = self.ctx_size(node)
    self.advance_to_week(node, "memory")
    self.mine_period(node, INTERVAL, SPACING // 8)
    assert_equal(self.ctx_size(node), before + 2)

    # 8x too slow → -2 steps, never below the floor 27
    before = self.ctx_size(node)
    self.advance_to_week(node, "memory")
    self.mine_period(node, INTERVAL, SPACING * 8)
    assert_equal(self.ctx_size(node), max(before - 2, 27))

    # minor rounds never move
    assert_equal(self.minor_rounds(node), 16)
```

Floor-boundary sub-case: drive the value to `28`, run one 8×-slow period → `27` (a `-1` step
because `-2` would underflow), another slow period → still `27`. The floor composes with the
step clamp.

## Case B-neg — the memory value must be enforced, not just floor-checked

Today any `nMajorWorkCtxSize >= 27` is accepted; a miner could ignore the retarget entirely. This
pins the new expected-value rejection (`bad-ctam-major`, plan.md §3) that must land next to
`bad-diffbits`. Requires submitting a hand-built block (`submitblock` / a debug override knob).

```python
def test_memory_value_enforced(self):
    node = self.nodes[0]
    self.advance_to_week(node, "memory")
    expected = self.expected_next_ctx_size(node)   # what GetNextCtamMajor returns

    # >= floor but not the expected value → rejected with the NEW reason
    bad_hi = self.build_block(node, ctx_size=expected + 1)
    assert_raises_rpc_error(-25, "bad-ctam-major", node.submitblock, bad_hi.serialize().hex())
    if expected - 1 >= 27:
        bad_lo = self.build_block(node, ctx_size=expected - 1)
        assert_raises_rpc_error(-25, "bad-ctam-major", node.submitblock, bad_lo.serialize().hex())

    # below the floor → still the pre-existing floor rejection (regression guard)
    bad_floor = self.build_block(node, ctx_size=26)
    assert_raises_rpc_error(-25, "bad-major-work-ctx-size", node.submitblock, bad_floor.serialize().hex())

    # exactly expected → accepted
    assert_equal(node.submitblock(self.build_block(node, ctx_size=expected).serialize().hex()), None)
```

A `>= 27` but wrong value moving from "accepted" (today) to "`bad-ctam-major`" is the
fixed→adjustable transition — the point of GIP-0003.

## Carry-forward check (run after every adjustment above)

```python
def assert_other_value_frozen(self, node, adjusted, parent_hash):
    prev, cur = self.header(node, parent_hash), self.header(node)
    if adjusted == "energy":
        assert_equal(cur["major_work_ctx_size"], prev["major_work_ctx_size"])
        assert_equal(cur["minor_work_rounds"],   prev["minor_work_rounds"])
    else:
        assert_equal(cur["bits"], prev["bits"])
```

## Cadence check

Walk block-by-block across an odd→even→odd sequence recording
`(height, parity, bits, major_work_ctx_size)`; assert:

- `bits` changes only at period boundaries whose parent MTP falls in an odd week;
- `major_work_ctx_size` changes only at period boundaries whose parent MTP falls in an even week;
- neither value ever changes outside a period boundary;
- parity is computed from the parent `mediantime` — mining a block with a far-future `nTime` in
  the last block of a week must not flip which value adjusts.

## Caveats

1. **Timing determinism.** The clamps depend on the period's observed timespan (block `nTime`
   deltas). MTP monotonicity or time-coercion can shift individual block times; always compute
   expected values from times read back via RPC.
2. **CTAM is required throughout** — every block is CTAM-mined; this is an integration test.
   Memory retargets additionally exercise the CTAM `context_size` resize path, which is itself
   part of what's being validated.
3. **Exact integers** are better asserted without daemon and timing dependencies — hence the
   mirror below.

### Optional C++ deterministic mirror (`src/test/biweekly_difficulty_tests.cpp`)

- Energy: over a synthetic `CBlockIndex` chain with known times, the week-gated recompute must
  return bit-for-bit what `CalculateNextWorkRequired` returns for the same inputs.
- Memory: `GetNextCtamMajor` over known times returns `clamp(prev + delta, 27, MAX)` with
  `delta ∈ [-2, +2]` derived from the identically clamped timespan ratio — the daemon-free proof
  that the memory jump limit *is* the Bitcoin Core jump limit.

## Success criteria

- Energy-week adjustments move `nBits` at most 4× per period and hit the clamp exactly on 8×
  fast/slow periods.
- Memory-week adjustments move `nMajorWorkCtxSize` at most ±2 steps per period, hit the clamp
  exactly, respect the `27` floor, and keep `nMinorWorkRounds == 16`.
- A block with `nMajorWorkCtxSize >= 27` but ≠ the expected value is rejected `bad-ctam-major`;
  below-floor still rejects `bad-major-work-ctx-size`.
- Every adjustment leaves the other difficulty value byte-identical to the parent's.
- Adjustments fire only at period boundaries in their own week, parity derived from parent MTP.
