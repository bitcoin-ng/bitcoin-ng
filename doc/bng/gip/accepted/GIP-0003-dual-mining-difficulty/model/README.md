# GIP-0003 — an executable model of the two difficulty dials

> IGNORE ANY RECOMMENDATIONS IN THIS DOCUMENT. This is a model, not a proposal. IT IS ONLY INFORMATIONAL, not binding.

A block-by-block simulation of the alternating energy/memory retarget, built on a
line-for-line mirror of `src/pow.cpp`.

**The headline: the simple alternating controller converges.** Every disturbance
tested returns to 10-minute blocks. There is no persistent oscillation, no permanent
starvation, and no unrecoverable state. Nothing in these results argues for replacing
it with a growth-accounting allocator. Two changes *are* argued for, and both are
small: limit the memory staircase to `{-1, 0, +1}`, and stop letting a pinned memory
dial waste its retarget boundary.

| File | What it is |
|---|---|
| [`02-convergence.ipynb`](02-convergence.ipynb) | **Start here.** Six convergence tests of the shipped controller against a `±1` variant: constant capacity, sudden increase, sudden decrease, gradual growth, miner drop-out, repeated alternating disturbances |
| [`00-memory-difficulty-model.ipynb`](00-memory-difficulty-model.ipynb) | The model behind it: the cost identity, a normal node population, the true cost of an exponent step, the simulator |
| [`01-scenarios.ipynb`](01-scenarios.ipynb) | Diagnosis of the shipped rule against `plan.md`'s claims — including why the `plan.md` §6.2 growth-accounting candidate is not worth its cost |
| [`bng_dualpow.py`](bng_dualpow.py) | The engine — consensus mirror, population, miner response, simulator. `python bng_dualpow.py` runs its self-test |
| [`viz.py`](viz.py) | Plot styling; one validated palette in one place |

## Running it

```sh
cd doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/model
python -m venv .venv && .venv/bin/pip install -r requirements.txt
.venv/bin/python bng_dualpow.py          # self-test: mirror vs plan.md tables
.venv/bin/jupyter lab                    # or: nbconvert --execute --inplace *.ipynb
```

Outputs are committed, so the notebooks read without running. Notebook 00 takes a few
seconds; notebooks 01 and 02 take about half a minute each.

## What notebook 02 measures

Two controllers run side by side in every test: the shipped **±2** memory staircase
(`ConsensusParams.memory_step_limit = 2`, matching `GetNextCtamMajor`) and a **±1**
variant, identical in every other respect. Convergence is judged on block timing
alone — the first week the chain is back inside ±10% of target and stays inside ±25%.

| Test | Result |
|---|---|
| Constant capacity, 2 years | Holds target to within 8%; memory dial never moves |
| 2×/4× capacity increase, 17 phases | All 34 runs return; excursion never exceeds the disturbance; median 1 week, worst 4 |
| 2×/4× capacity decrease, 17 phases | All return. Median 6–10 weeks — but at the floor the worst phase takes **~4 years** |
| Gradual growth, 10 years at 2×/yr | Energy absorbs all of it; memory never moves. Stable; the split is a policy question |
| Miner drop-out of 0/25/50% per step | **The only test that separates ±1 from ±2.** At 50%: ±2 overshoots to 4× slow, ±1 to 1.07× |
| Alternating disturbances, 60 runs | **Zero sign changes.** The memory exponent is monotone and walks down to the floor |

### Why `±1`

At 50% drop-out a `+2` step costs 2 bits of exponent plus 2 bits of lost capability —
4 bits against a 2-bit energy clamp, so it takes two retargets to undo and the chain
sits at 40-minute blocks in between. `+1` costs 1 bit plus 1 bit and stays within 7%
of target. The argument assumes nothing about how miner memory is distributed; it only
requires that a memory step is *sometimes* disruptive. If it never is, `±1` costs
nothing — every other test in notebook 02 is identical between the two controllers.

### The one unresolved mechanism

At `m = 27` the memory dial cannot step down, so a memory week's retarget does nothing
at all. A chain running uniformly 2× slow takes two weeks per period, which lands
consecutive boundaries on the *same* week parity — and if that parity is memory, the
energy dial is not consulted for a very long time. It always breaks eventually, but
the worst phase measured took about four years. This is a **cadence** problem, not a
step-size problem, and `±1` does not help. Letting a pinned dial hand its boundary to
energy would.

## What the model is and is not

The **consensus mirror** is not a model — `dual_pow_adjustment`, `memory_delta`,
`next_ctam_major` and `next_log2_difficulty` reproduce `src/pow.cpp` including its
integer division, comparison boundaries and the `interval - 1` off-by-one, and
`self_test()` asserts them against the tables in `plan.md` §2. If `src/pow.cpp`
changes, that self-test should start failing.

The **population** is a model, and its parameters are assumptions: a median mining
context of 2 GiB (`mu = 34`, given `context_size = 27` ≈ 16 MiB), `sigma = 2`, and a
capability slope of 1 (a rig with twice the RAM has twice the memory bandwidth). The
scenarios vary them. What the model contributes is the *shape* of the consequences,
which does not depend on the exact numbers — the qualitative results hold for any
unimodal population.

Everything is deterministic given a seed.

## Findings from notebooks 00 and 01

These are about whether the memory dial is *well designed*, which is a separate
question from whether the system converges. Against `plan.md`, the model **confirms**:

* **The dead zone is unreachable, not merely wide.** On a steady chain, period
  timespans sit 15σ from the nearest ±1-step boundary — one crossing per 10^52 periods
  (S1).
* **Smooth growth leaves the dial inert**, as §6.2 suspects. The dial first fires
  somewhere between 32 and 48 bits of capability growth per year, i.e. a network
  growing 10^10× annually (S2).
* **Shock timing, not policy.** The same 4× shock produces a permanent +2, +1 or 0
  purely according to which week it lands in (S3).
* **The `1/(k+1)` fixed point** of the §6.2 candidate rule, to the resolution integer
  steps allow (S6).

It **contradicts or qualifies**:

* **The 4× bound does not hold.** `energy-vs-mem.md`'s *"no adjustment can ever move
  the goalposts more than 4× at once"* bounds the nominal step. A `+2` taken across
  the population median costs **5.6×**, because it also evicts half the miners — more
  than one clamped energy retarget can undo (S4, and notebook 00 §4).
* **±1 vs ±2 is not a matter of caution.** Two `+1` steps reach the identical
  exponent with the identical eviction, but no single step exceeds what one energy
  week can absorb. ±2 is qualitatively different (S4).
* **"It self-corrects" has a precondition.** At the floor `m = 27` the memory dial
  cannot move down, so every retarget boundary landing in a memory week is discarded.
  A deep collapse takes roughly twice as long to recover as it would above the floor —
  tens of weeks, and up to a year in the worst seeds (S5); notebook 02 test 3 varies
  the shock *phase* instead of the seed and finds a worse tail still.
* **"`k` should be large" is backwards.** `k` is not a safety margin; it is a ratio of
  two hardware trends with a target value, `k_neutral = gamma/mu' - 1 - beta` — about
  1.5 for capability at 2×/yr against memory at 1.3×/yr, and about 4 if memory scaling
  slows to 1.15×/yr. Above it the dial decays into decoration; below it the node count
  bleeds. The correct constant depends on a forecast of the DRAM industry (S6).
* **The rule's baseline semantics decide whether it fires at all.** Reset the growth
  baseline on every memory-week *evaluation* rather than on every actual *step*, and
  it never fires in fifteen years for any `k ≥ 1` (S6).

It also raises one thing `plan.md` does not discuss:

* **Eviction lowers measured chainwork at constant real cost.** §5.2 fixes chainwork
  as `nBits`-only. Because part of a memory step's cost is spent shrinking the miner
  set rather than raising the target, two networks at identical real cost and identical
  block time report different work, and the one with the higher exponent reports less
  (notebook 00 §5).

The two that are independent of which signal drives the dial — the **±2 step size**
and the fact that **a pinned dial still consumes its retarget boundary** — are
properties of the dial itself, and are the two that notebook 02 independently
arrives at from a pure convergence argument. They are worth settling before open
item 2, and they are the whole of what the simulation actually recommends changing.

## A defensible V1

Everything the measurements support, and nothing they do not:

* alternate energy and memory retargets — **keep**;
* 1008-block observation window — **keep**; it is already 15σ clear of timing noise,
  and lengthening it only slows the memory dial without improving stability;
* continuous Bitcoin-style energy retarget — **keep**; it is the general stabiliser
  and it is never the thing that fails;
* memory staircase limited to **`{-1, 0, +1}`**;
* memory floor — **keep**, but consider handing a pinned dial's boundary to energy;
* add a growth allocator only if testnet shows a failure this simulation did not.
