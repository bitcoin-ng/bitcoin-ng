#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Executable model of the GIP-0003 dual difficulty dials.

This module is the shared engine behind the notebooks in this directory. It has
three layers:

1. **Consensus mirror** — `dual_pow_adjustment`, `memory_delta`,
   `next_ctam_major`, `next_log2_difficulty`: line-for-line reimplementations of
   `src/pow.cpp` (`GetDualPowAdjustment`, `GetNextCtamMajor`,
   `CalculateNextWorkRequired`), in log2-difficulty space instead of compact
   `nBits`. Integer division and comparison boundaries are reproduced exactly so
   the quantization table in `plan.md` §2 can be asserted rather than assumed.

2. **Node population** — `NodePopulation`: the miner population as a *normal
   distribution over `log2(context bytes a node can hold)`*. This is the piece
   `plan.md` does not model. It turns `nMajorWorkCtxSize` into a hard cutoff on
   the population: a node with capacity exponent `c < m` cannot hold the context
   at all and leaves the network.

3. **Simulator** — `simulate`: block-by-block Poisson arrivals driven by the two
   dials and the surviving population, with height-based retarget boundaries and
   MTP-derived week parity, exactly as consensus computes them.

Units and the cost identity
---------------------------
Let `D` be expected attempts per block (`2^256/(target+1)`, i.e. `GetBlockProof`),
`m` the context exponent `nMajorWorkCtxSize`, and `R` the network's aggregate raw
capability in *work units per second*, where one attempt at exponent `m` costs
`2^m` work units (the memory-hard hash touches the whole context, so an attempt
scales with context size). Expected block interval is then

    interval = D * 2^m / R_eff(m)          R_eff(m) = R * S(m)

with `S(m)` the share of raw capability still able to participate at exponent
`m`. `plan.md` §6 works with `S(m) == 1`, which gives the identity

    log2(D) + m = log2(R * spacing)

Introducing the population makes `S` a function of `m`, and the identity becomes

    log2(D) + m - log2(S(m)) = log2(R * spacing)

The extra `-log2(S(m))` term is the whole subject of the notebooks: it is why a
`+1` memory step costs the network strictly more than the nominal 2x.
"""

from __future__ import annotations

import bisect
import math
from dataclasses import dataclass, field, replace
from typing import Callable, Sequence

import numpy as np
from scipy.stats import norm

__all__ = [
    "BNG_MAJOR_WORK_CTX_SIZE_DEFAULT",
    "CTX_EXPONENT_BYTES_SHIFT",
    "ENERGY",
    "MEMORY",
    "SECONDS_PER_YEAR",
    "ctx_bytes",
    "format_ctx",
    "ConsensusParams",
    "MAINNET",
    "REGTEST",
    "KISS",
    "MinerResponse",
    "MINERS_UNAFFECTED",
    "NodePopulation",
    "SimConfig",
    "SimResult",
    "capability_schedule",
    "clamp_timespan",
    "dual_pow_adjustment",
    "equilibrium_log2_difficulty",
    "memory_delta",
    "next_ctam_major",
    "next_log2_difficulty",
    "simulate",
    "week_index",
    "self_test",
]

# src/pow.h
BNG_MAJOR_WORK_CTX_SIZE_DEFAULT = 27

#: GIP-0004 `protocol-extension.md` §"The initial floor for the major CTAM
#: difficulty is `context_size = 27`, which corresponds to about 16 MiB of CTAM
#: state" — so the exponent counts context *bits*, and bytes are `2^(m-3)`.
#: Only the axis labels care; every rule in this model is relative.
CTX_EXPONENT_BYTES_SHIFT = 3

ENERGY = "energy"
MEMORY = "memory"

SECONDS_PER_YEAR = 365.25 * 24 * 3600
LN2 = math.log(2.0)


def ctx_bytes(m):
    """Context size in bytes for exponent `m` (27 -> 16 MiB)."""
    return 2.0 ** (np.asarray(m, dtype=float) - CTX_EXPONENT_BYTES_SHIFT)


def format_ctx(m) -> str:
    """Human-readable context size, e.g. `format_ctx(34) == '2 GiB'`."""
    b = float(ctx_bytes(m))
    for unit, scale in (("TiB", 2**40), ("GiB", 2**30), ("MiB", 2**20), ("KiB", 2**10)):
        if b >= scale:
            v = b / scale
            return f"{v:.0f} {unit}" if v >= 10 or v == int(v) else f"{v:.1f} {unit}"
    return f"{b:.0f} B"


# --------------------------------------------------------------------------
# 1. Consensus mirror (src/pow.cpp)
# --------------------------------------------------------------------------


@dataclass(frozen=True)
class ConsensusParams:
    """The subset of `Consensus::Params` the dual-dial retarget reads."""

    pow_target_spacing: int = 10 * 60
    pow_target_timespan: int = 7 * 24 * 60 * 60
    dual_pow_epoch: int = 1769169600
    dual_pow_week_seconds: int = 7 * 24 * 60 * 60
    ctx_floor: int = BNG_MAJOR_WORK_CTX_SIZE_DEFAULT
    no_retargeting: bool = False

    #: Largest exponent move per memory retarget. `2` is what `src/pow.cpp` ships
    #: (the log2 image of Bitcoin's 4x clamp); `1` is the KISS variant, which caps
    #: the largest single transition at 2x. Notebook 02 compares them.
    memory_step_limit: int = 2

    @property
    def interval(self) -> int:
        """`Consensus::Params::DifficultyAdjustmentInterval()` — blocks per period."""
        return self.pow_target_timespan // self.pow_target_spacing

    @property
    def periods_per_week(self) -> float:
        return self.dual_pow_week_seconds / self.pow_target_timespan


#: `src/kernel/chainparams.cpp:153` — 1008 blocks, one week per retarget period.
MAINNET = ConsensusParams()

#: Mainnet with the memory dial capped at one exponent step per adjustment.
#: The only difference from `MAINNET`; everything else is byte-for-byte the same rule.
KISS = ConsensusParams(memory_step_limit=1)

#: `src/kernel/chainparams.cpp:571` — four blocks per period, two periods per week.
REGTEST = ConsensusParams(
    pow_target_timespan=4 * 10 * 60,
    dual_pow_epoch=1598880000,
    dual_pow_week_seconds=8 * 10 * 60,
)


def week_index(parent_mtp: int, params: ConsensusParams) -> int:
    """0-based week index, from the parent's median time past.

    Mirrors `GetDualPowAdjustment`: anything at or before the epoch is week 0,
    which keeps synthetic test chains well-defined. The GIP text's 1-based
    `week_number` is `week_index + 1`.
    """
    if parent_mtp <= params.dual_pow_epoch:
        return 0
    return (parent_mtp - params.dual_pow_epoch) // params.dual_pow_week_seconds


def dual_pow_adjustment(parent_mtp: int, params: ConsensusParams) -> str:
    """Which dial may move — `ENERGY` on even week indices, `MEMORY` on odd."""
    return ENERGY if week_index(parent_mtp, params) % 2 == 0 else MEMORY


def clamp_timespan(actual_timespan: int, params: ConsensusParams) -> int:
    """Bitcoin Core's 4x jump limit, shared by both dials."""
    return int(
        min(
            max(actual_timespan, params.pow_target_timespan // 4),
            params.pow_target_timespan * 4,
        )
    )


def memory_delta(actual_timespan: int, params: ConsensusParams) -> int:
    """Exponent step for the memory dial, mirroring `GetNextCtamMajor`.

    The comparisons run against the *clamped* timespan and use integer division,
    exactly as the C++ does. Equivalent to `delta = trunc(-log2 r)` for
    `r = clamp(actual, T/4, 4T) / T`, i.e. only complete factor-of-2 deviations
    count and the rounding is toward zero — hence a factor-4 dead zone.

    `params.memory_step_limit` then caps the result. At the shipped value of 2 this
    is a no-op; at 1 the staircase becomes `-1/0/+1` and the largest single memory
    transition is 2x instead of 4x. The dead zone is unchanged either way — the cap
    only bites on periods that were already outside it.
    """
    t = params.pow_target_timespan
    a = clamp_timespan(actual_timespan, params)
    if a <= t // 4:
        delta = 2
    elif a <= t // 2:
        delta = 1
    elif a >= t * 4:
        delta = -2
    elif a >= t * 2:
        delta = -1
    else:
        delta = 0
    limit = params.memory_step_limit
    return max(-limit, min(limit, delta))


def next_ctam_major(prev_ctx: int, actual_timespan: int, params: ConsensusParams) -> int:
    """`GetNextCtamMajor` body, given an already-established retarget event."""
    previous = max(int(prev_ctx), params.ctx_floor)
    if params.no_retargeting:
        return previous
    return max(params.ctx_floor, previous + memory_delta(actual_timespan, params))


def next_log2_difficulty(
    prev_log2_d: float,
    actual_timespan: int,
    params: ConsensusParams,
    log2_d_min: float | None = None,
) -> float:
    """`CalculateNextWorkRequired` in log2-difficulty space.

    Core scales the *target* by `clamp(actual)/T`; difficulty is the reciprocal
    of the target, so `log2(D)` shifts by `log2(T / clamp(actual))`. `log2_d_min`
    is the `powLimit` floor (difficulty can never fall below it); mainnet-scale
    runs never approach it, so it defaults to unbounded.
    """
    if params.no_retargeting:
        return prev_log2_d
    a = clamp_timespan(actual_timespan, params)
    new = prev_log2_d + math.log2(params.pow_target_timespan / a)
    if log2_d_min is not None:
        new = max(new, log2_d_min)
    return new


def median_time_past(times: np.ndarray, height: int) -> int:
    """`CBlockIndex::GetMedianTimePast()` — median of this block and 10 ancestors."""
    lo = max(0, height - 10)
    window = np.sort(times[lo : height + 1])
    return int(window[len(window) // 2])


# --------------------------------------------------------------------------
# 2. The node population
# --------------------------------------------------------------------------


@dataclass(frozen=True)
class NodePopulation:
    """Miners as a normal distribution over usable-memory exponent.

    Node `i` can devote `2^{c_i}` bytes to a CTAM context, with

        c_i ~ Normal(mu, sigma^2)

    and contributes raw capability (memory bandwidth) `w_i` with

        log2(w_i) = const + capability_slope * (c_i - mu) + noise

    A node participates iff `c_i >= m`; below that it cannot hold the context at
    all, so it contributes nothing. Two survival shares follow, and they are not
    the same number:

    * `share_nodes(m)` — fraction of *nodes* still mining. The decentralization
      readout.
    * `share_capability(m)` — fraction of raw *capability* still mining. What
      block timing actually feels.

    With `capability_slope > 0` the big rigs hold both more RAM and more
    bandwidth, so capability survives a rising `m` better than node count does.
    The closed form is a mean shift: for `X ~ Normal(mu, sigma^2)`,
    `E[2^{lambda (X-mu)} 1{X>=m}] / E[2^{lambda (X-mu)}]
     = Q((m - mu - lambda * sigma^2 * ln2) / sigma)`.
    """

    mu: float = 34.0  # 2 GiB median mining context
    sigma: float = 2.0  # +-1 sigma spans 512 MiB .. 8 GiB
    capability_slope: float = 1.0

    @property
    def capability_mu(self) -> float:
        """Mean of the capability-weighted capacity distribution."""
        return self.mu + self.capability_slope * self.sigma**2 * LN2

    def z_nodes(self, m: float | np.ndarray) -> float | np.ndarray:
        return (np.asarray(m, dtype=float) - self.mu) / self.sigma

    def z_capability(self, m: float | np.ndarray) -> float | np.ndarray:
        return (np.asarray(m, dtype=float) - self.capability_mu) / self.sigma

    def share_nodes(self, m: float | np.ndarray):
        return norm.sf(self.z_nodes(m))

    def share_capability(self, m: float | np.ndarray):
        return norm.sf(self.z_capability(m))

    def log2_share_capability(self, m: float | np.ndarray):
        """Stable in the deep tail, where `share_capability` underflows."""
        return norm.logsf(self.z_capability(m)) / LN2

    def log2_share_nodes(self, m: float | np.ndarray):
        return norm.logsf(self.z_nodes(m)) / LN2

    def eviction_elasticity(self, m: float | np.ndarray):
        """`beta(m) = -d log2 S_capability / dm` — bits of capability lost per
        exponent step, *on top of* the nominal 1 bit from the 2^m attempt cost.

        This is the normal hazard rate over `sigma * ln2`. The true cost of a
        `+1` step is therefore `1 + beta(m)` bits, not 1.
        """
        z = self.z_capability(m)
        return norm.pdf(z) / np.maximum(norm.sf(z), 1e-300) / (self.sigma * LN2)

    def step_cost_bits(self, m: float | np.ndarray, delta: int = 1):
        """Actual slowdown, in bits, of moving the exponent by `delta`."""
        m = np.asarray(m, dtype=float)
        return delta + (self.log2_share_capability(m) - self.log2_share_capability(m + delta))

    def sample(self, n: int, rng: np.random.Generator, noise_sigma: float = 0.5):
        """Draw a concrete population — capacity exponent and raw capability weight.

        Used only for illustration; the simulator uses the closed forms above.
        """
        c = rng.normal(self.mu, self.sigma, size=n)
        log2_w = self.capability_slope * (c - self.mu) + rng.normal(0.0, noise_sigma, size=n)
        return c, np.exp2(log2_w)

    def grown(self, bits: float) -> "NodePopulation":
        """The same population with `bits` more mean capacity (hardware progress)."""
        return replace(self, mu=self.mu + bits)


@dataclass(frozen=True)
class MinerResponse:
    """How the network reacts to a memory step — a blunt knob, not a distribution.

    `NodePopulation` derives who drops out from an assumed capacity distribution.
    That is one hypothesis. This class is the alternative: state the reaction
    directly and sweep it, which is what a convergence test actually needs.

    * `loss_per_step` — fraction of mining capability that stops immediately when
      `m` rises by one exponent. `0.0` is "everyone already had the RAM"; `0.5` is
      "half the network cannot follow".
    * `recovery_halflife_days` — how quickly that capability comes back as miners
      add memory or reconfigure. `0` is instant adaptation; `math.inf` is never.

    A downward memory step returns nothing on its own; recovery is purely the
    half-life. Losses compound across steps.
    """

    loss_per_step: float = 0.0
    recovery_halflife_days: float = math.inf

    def after_step(self, lost: float, delta: int) -> float:
        """Fraction lost after an exponent move of `delta`, given `lost` already out."""
        if delta <= 0 or self.loss_per_step <= 0.0:
            return lost
        return 1.0 - (1.0 - lost) * (1.0 - self.loss_per_step) ** delta

    def decay(self, lost: float, seconds: float) -> float:
        """Fraction still out after `seconds` of adaptation."""
        if lost <= 0.0:
            return 0.0
        if self.recovery_halflife_days <= 0.0:
            return 0.0
        if not math.isfinite(self.recovery_halflife_days):
            return lost
        return lost * 0.5 ** (seconds / (self.recovery_halflife_days * 86400.0))


#: Nobody drops out — the optimistic case, and the default.
MINERS_UNAFFECTED = MinerResponse()


def equilibrium_log2_difficulty(
    log2_capability: float,
    ctx: int,
    pop: NodePopulation,
    params: ConsensusParams,
) -> float:
    """`log2 D` that puts the expected interval exactly at target spacing."""
    return (
        log2_capability
        + float(pop.log2_share_capability(ctx))
        - ctx
        + math.log2(params.pow_target_spacing)
    )


# --------------------------------------------------------------------------
# 3. Simulator
# --------------------------------------------------------------------------


def capability_schedule(
    base_log2: float,
    growth_bits_per_year: float = 0.0,
    shocks: Sequence[tuple[float, float]] = (),
) -> Callable[[float], float]:
    """Build `log2 R(t)`: exponential trend plus instantaneous step shocks.

    `shocks` are `(t_seconds, delta_bits)` pairs — `(t, -2.0)` is a 4x hashrate
    collapse at `t`, `(t, +1.0)` a doubling.
    """
    ordered = sorted(shocks)
    times = [t for t, _ in ordered]
    cum: list[float] = []
    running = 0.0
    for _, d in ordered:
        running += d
        cum.append(running)

    def f(t: float) -> float:
        base = base_log2 + growth_bits_per_year * (t / SECONDS_PER_YEAR)
        if not times:
            return base
        i = bisect.bisect_right(times, t)
        return base + (cum[i - 1] if i else 0.0)

    return f


@dataclass
class SimConfig:
    """One simulation run."""

    n_blocks: int
    params: ConsensusParams = MAINNET
    pop: NodePopulation = field(default_factory=NodePopulation)

    #: `log2 R(t)`, t in seconds from chain start. See `capability_schedule`.
    log2_capability: Callable[[float], float] = field(
        default_factory=lambda: capability_schedule(93.0)
    )
    #: Mean-capacity growth of the *population* (hardware progress), bits/year.
    memory_growth_bits_per_year: float = 0.0
    #: How miners react to an upward memory step. Independent of `pop`; set `pop`
    #: thick to make this the only capacity effect.
    miner_response: MinerResponse = MINERS_UNAFFECTED

    start_ctx: int = BNG_MAJOR_WORK_CTX_SIZE_DEFAULT
    #: `None` -> start in equilibrium at `start_ctx`.
    start_log2_d: float | None = None

    #: "timing"   — the shipped `GetNextCtamMajor` (reads block timing).
    #: "growth"   — plan.md §6 item 2 candidate: driven by cumulative energy growth.
    #: "frozen"   — memory dial pinned; the pre-GIP-0003 behaviour, for contrast.
    #: "scripted" — NOT a consensus rule. A counterfactual probe: force the dial
    #:              by hand at chosen memory-week boundaries to measure what a
    #:              step actually costs the network. See `scripted_steps`.
    memory_rule: str = "timing"
    #: "scripted" rule: {0-based memory-boundary ordinal: exponent delta}.
    scripted_steps: dict[int, int] = field(default_factory=dict)
    #: "growth" rule: bits of energy growth that buy one exponent step.
    k: float = 8.0
    #: "growth" rule: reset the growth baseline on every memory-week evaluation
    #: (True) or only when the dial actually moves (False). See notebook 01 §6 —
    #: the choice decides whether the rule can ever fire at realistic growth rates.
    reset_growth_baseline_on_evaluation: bool = False

    #: Poisson block arrivals (True) or exactly the expected interval (False).
    stochastic: bool = True
    seed: int = 0x0003


@dataclass
class SimResult:
    """Per-block chain state plus a log of retarget events."""

    cfg: SimConfig
    time: np.ndarray  # block timestamps (seconds)
    log2_d: np.ndarray  # log2 expected attempts per block
    ctx: np.ndarray  # nMajorWorkCtxSize
    log2_capability: np.ndarray  # log2 R(t)
    log2_share_capability: np.ndarray  # log2 S(m) in force at each block
    lost_capability: np.ndarray  # fraction sidelined by the miner response
    share_nodes: np.ndarray  # fraction of nodes able to participate
    share_capability: np.ndarray  # fraction of raw capability participating
    events: list[dict]  # one entry per retarget-period boundary

    @property
    def height(self) -> np.ndarray:
        return np.arange(len(self.time))

    @property
    def log2_effective_capability(self) -> np.ndarray:
        """Everything actually mining: `log2(R * S(m) * (1 - lost))`."""
        return (
            self.log2_capability
            + self.log2_share_capability
            + np.log2(np.maximum(1.0 - self.lost_capability, 1e-12))
        )

    @property
    def expected_interval(self) -> np.ndarray:
        """Mean block interval implied by the state in force at each block.

        `D * 2^m / effective capability` — the noise-free signal the realized
        intervals fluctuate around, and the honest way to read a recovery curve.
        """
        return np.exp2(self.log2_d + self.ctx - self.log2_effective_capability)

    @property
    def deviation_bits(self) -> np.ndarray:
        """`log2(expected interval / target)` — 0 is on schedule."""
        return np.log2(self.expected_interval / self.cfg.params.pow_target_spacing)

    @property
    def interval(self) -> np.ndarray:
        """Realized inter-block times."""
        return np.diff(self.time)

    @property
    def days(self) -> np.ndarray:
        return (self.time - self.time[0]) / 86400.0

    @property
    def weeks(self) -> np.ndarray:
        return (self.time - self.cfg.params.dual_pow_epoch) / self.cfg.params.dual_pow_week_seconds

    def event_frame(self) -> dict[str, np.ndarray]:
        """Column-oriented view of `events`, convenient for plotting."""
        if not self.events:
            return {}
        keys = self.events[0].keys()
        return {k: np.array([e[k] for e in self.events]) for k in keys}

    def period_ratios(self, dial: str | None = None) -> np.ndarray:
        """`r = actual/target` measured at each boundary (optionally one dial)."""
        return np.array(
            [
                e["actual_timespan"] / self.cfg.params.pow_target_timespan
                for e in self.events
                if dial is None or e["dial"] == dial
            ]
        )


def simulate(cfg: SimConfig) -> SimResult:
    """Run a chain block by block under the two dials.

    Fidelity notes:

    * Retarget boundaries are height-based (`(height) % interval == 0`) while
      week parity is time-based (parent MTP), exactly as in consensus — so the
      two can drift apart, which is scenario 5 in notebook 01.
    * The observed timespan spans `interval - 1` gaps, not `interval`
      (Bitcoin's off-by-one, inherited verbatim).
    * Timestamps are honest: a block's timestamp is its arrival time.
    * Population parameters are refreshed once per retarget period, not per
      block — hardware does not move measurably inside 1008 blocks, and it keeps
      the survival-share evaluation off the hot path.
    """
    p = cfg.params
    n = cfg.n_blocks
    rng = np.random.default_rng(cfg.seed)
    draws = rng.exponential(size=n) if cfg.stochastic else np.ones(n)

    pop = cfg.pop
    t0 = float(p.dual_pow_epoch)
    log2_r0 = cfg.log2_capability(0.0)
    start_log2_d = (
        cfg.start_log2_d
        if cfg.start_log2_d is not None
        else equilibrium_log2_difficulty(log2_r0, cfg.start_ctx, pop, p)
    )

    time = np.zeros(n, dtype=np.int64)
    log2_d = np.zeros(n, dtype=float)
    ctx = np.zeros(n, dtype=np.int32)
    log2_cap = np.zeros(n, dtype=float)
    log2_share = np.zeros(n, dtype=float)
    lost_cap = np.zeros(n, dtype=float)
    events: list[dict] = []
    memory_boundaries_seen = 0
    lost = 0.0

    # Burn-in: 11 blocks at exactly target spacing so MTP is defined and the
    # first period has a full ancestor window.
    burn = min(11, n)
    for h in range(burn):
        time[h] = int(t0 + h * p.pow_target_spacing)
        log2_d[h] = start_log2_d
        ctx[h] = cfg.start_ctx
        log2_cap[h] = cfg.log2_capability(time[h] - t0)
        log2_share[h] = float(pop.log2_share_capability(cfg.start_ctx))

    # Cached, refreshed at period boundaries.
    cur_pop = pop
    cur_ctx_cached = int(cfg.start_ctx)
    log2_share_cap = float(cur_pop.log2_share_capability(cur_ctx_cached))
    growth_baseline = start_log2_d  # "growth" rule: log2 D at last memory adjustment

    for h in range(burn, n):
        prev = h - 1
        boundary = (prev + 1) % p.interval == 0

        d = log2_d[prev]
        c = int(ctx[prev])

        if boundary:
            first = prev - (p.interval - 1)
            assert first >= 0
            actual = int(time[prev] - time[first])
            mtp = median_time_past(time, prev)
            dial = dual_pow_adjustment(mtp, p)
            event = {
                "height": h,
                "time": int(time[prev]),
                "week_index": week_index(mtp, p),
                "dial": dial,
                "actual_timespan": actual,
                "log2_d_before": d,
                "ctx_before": c,
                "delta_ctx": 0,
                "log2_d_delta": 0.0,
            }

            if dial == ENERGY:
                d = next_log2_difficulty(d, actual, p)
                event["log2_d_delta"] = d - event["log2_d_before"]
            elif cfg.memory_rule == "timing":
                c = next_ctam_major(c, actual, p)
                event["delta_ctx"] = c - event["ctx_before"]
            elif cfg.memory_rule == "scripted":
                delta = int(cfg.scripted_steps.get(memory_boundaries_seen, 0))
                c = max(p.ctx_floor, c + delta)
                event["delta_ctx"] = c - event["ctx_before"]
            elif cfg.memory_rule == "growth":
                g = d - growth_baseline
                delta = int(max(-2, min(2, math.trunc(g / cfg.k))))
                if not p.no_retargeting:
                    c = max(p.ctx_floor, c + delta)
                event["delta_ctx"] = c - event["ctx_before"]
                event["growth_bits"] = g
                if cfg.reset_growth_baseline_on_evaluation or event["delta_ctx"] != 0:
                    growth_baseline = d
            elif cfg.memory_rule != "frozen":
                raise ValueError(f"unknown memory_rule {cfg.memory_rule!r}")

            if dial == MEMORY:
                memory_boundaries_seen += 1
            # Miners react to an upward step before the next block is mined.
            lost = cfg.miner_response.after_step(lost, event["delta_ctx"])
            event["log2_d_after"] = d
            event["ctx_after"] = c
            event["lost_capability"] = lost
            events.append(event)

            # Hardware progress, applied once per period.
            elapsed_years = (time[prev] - t0) / SECONDS_PER_YEAR
            cur_pop = pop.grown(cfg.memory_growth_bits_per_year * elapsed_years)
            cur_ctx_cached = -1  # force refresh below

        if c != cur_ctx_cached:
            cur_ctx_cached = c
            log2_share_cap = float(cur_pop.log2_share_capability(c))

        elapsed = float(time[prev] - t0)
        log2_r = cfg.log2_capability(elapsed)
        log2_lost = math.log2(max(1.0 - lost, 1e-12))
        log2_interval = d + c - (log2_r + log2_share_cap + log2_lost)
        dt = math.exp2(log2_interval) * draws[h]

        time[h] = time[prev] + max(1, int(round(dt)))
        log2_d[h] = d
        ctx[h] = c
        log2_cap[h] = log2_r
        log2_share[h] = log2_share_cap
        lost_cap[h] = lost
        lost = cfg.miner_response.decay(lost, dt)

    final_pop_shift = cfg.memory_growth_bits_per_year * ((time - t0) / SECONDS_PER_YEAR)
    shifted_mu = pop.mu + final_pop_shift
    z_nodes = (ctx - shifted_mu) / pop.sigma
    z_cap = (ctx - (shifted_mu + pop.capability_slope * pop.sigma**2 * LN2)) / pop.sigma

    return SimResult(
        cfg=cfg,
        time=time,
        log2_d=log2_d,
        ctx=ctx,
        log2_capability=log2_cap,
        log2_share_capability=log2_share,
        lost_capability=lost_cap,
        share_nodes=norm.sf(z_nodes),
        share_capability=norm.sf(z_cap),
        events=events,
    )


# --------------------------------------------------------------------------
# Consistency checks against plan.md / src/pow.cpp
# --------------------------------------------------------------------------


def self_test() -> None:
    """Assert the mirror matches the specification tables. Raises on mismatch."""
    p = MAINNET
    t = p.pow_target_timespan
    assert p.interval == 1008

    # plan.md §2 quantization table, boundaries included.
    assert memory_delta(t // 8, p) == 2  # clamped to T/4
    assert memory_delta(t // 4, p) == 2
    assert memory_delta(t // 4 + 1, p) == 1
    assert memory_delta(t // 2, p) == 1
    assert memory_delta(t // 2 + 1, p) == 0
    assert memory_delta(t, p) == 0
    assert memory_delta(2 * t - 1, p) == 0
    assert memory_delta(2 * t, p) == -1
    assert memory_delta(4 * t - 1, p) == -1
    assert memory_delta(4 * t, p) == -2
    assert memory_delta(8 * t, p) == -2  # clamped to 4T

    # delta == trunc(-log2 r) on the clamped ratio.
    for actual in range(t // 8, 8 * t, t // 32):
        r = clamp_timespan(actual, p) / t
        assert memory_delta(actual, p) == math.trunc(-math.log2(r)), actual

    # Floor is never breached; steps never exceed +-2.
    assert next_ctam_major(27, 8 * t, p) == 27
    assert next_ctam_major(28, 4 * t, p) == 27
    assert next_ctam_major(27, t // 4, p) == 29

    # Week parity: week one (index 0) adjusts energy; at/before the epoch too.
    assert dual_pow_adjustment(p.dual_pow_epoch, p) == ENERGY
    assert dual_pow_adjustment(p.dual_pow_epoch - 10**6, p) == ENERGY
    assert dual_pow_adjustment(p.dual_pow_epoch + 1, p) == ENERGY
    assert dual_pow_adjustment(p.dual_pow_epoch + p.dual_pow_week_seconds, p) == MEMORY
    assert dual_pow_adjustment(p.dual_pow_epoch + 2 * p.dual_pow_week_seconds, p) == ENERGY

    # Energy dial: 4x clamp in both directions, exact elsewhere.
    assert math.isclose(next_log2_difficulty(50.0, t // 4, p), 52.0)
    assert math.isclose(next_log2_difficulty(50.0, t // 8, p), 52.0)
    assert math.isclose(next_log2_difficulty(50.0, 4 * t, p), 48.0)
    assert math.isclose(next_log2_difficulty(50.0, 2 * t, p), 49.0)
    assert math.isclose(next_log2_difficulty(50.0, t, p), 50.0)

    # Regtest shape: two retarget periods per week.
    assert REGTEST.interval == 4
    assert REGTEST.periods_per_week == 2.0

    # KISS variant: same dead zone, half the maximum transition.
    assert memory_delta(t // 8, KISS) == 1
    assert memory_delta(t // 4, KISS) == 1
    assert memory_delta(t // 2, KISS) == 1
    assert memory_delta(t, KISS) == 0
    assert memory_delta(2 * t - 1, KISS) == 0
    assert memory_delta(2 * t, KISS) == -1
    assert memory_delta(8 * t, KISS) == -1
    for actual in range(t // 8, 8 * t, t // 32):
        # The cap only ever bites outside the dead zone; inside it both agree on 0.
        assert abs(memory_delta(actual, KISS)) <= 1
        if memory_delta(actual, MAINNET) == 0:
            assert memory_delta(actual, KISS) == 0

    # Miner response: losses compound on upward steps and decay by half-life.
    mr = MinerResponse(loss_per_step=0.5, recovery_halflife_days=30.0)
    assert math.isclose(mr.after_step(0.0, 1), 0.5)
    assert math.isclose(mr.after_step(0.0, 2), 0.75)
    assert math.isclose(mr.after_step(0.5, 1), 0.75)
    assert mr.after_step(0.5, -1) == 0.5  # a downward step returns nothing by itself
    assert math.isclose(mr.decay(0.5, 30 * 86400), 0.25)
    assert MINERS_UNAFFECTED.after_step(0.0, 2) == 0.0
    assert MinerResponse(0.5, 0.0).decay(0.5, 1.0) == 0.0  # instant adaptation

    # A memory step really does slow the chain by the miner response as well.
    hit = simulate(SimConfig(n_blocks=8 * p.interval, seed=1, memory_rule="scripted",
                             scripted_steps={0: 1},
                             miner_response=MinerResponse(0.5, math.inf)))
    assert math.isclose(hit.deviation_bits.max(), 2.0, abs_tol=0.05)  # 1 bit step + 1 bit loss

    # Context sizing matches GIP-0004: exponent 27 is ~16 MiB of CTAM state.
    assert ctx_bytes(27) == 16 * 2**20
    assert format_ctx(27) == "16 MiB" and format_ctx(34) == "2 GiB"

    # Population: capability survives a rising m better than node count.
    pop = NodePopulation(mu=34.0, sigma=2.0, capability_slope=1.0)
    assert pop.share_capability(36.0) > pop.share_nodes(36.0)
    assert math.isclose(float(pop.share_nodes(pop.mu)), 0.5)
    assert pop.step_cost_bits(34.0, 1) > 1.0  # a +1 step costs more than 2x
    assert math.isclose(float(pop.step_cost_bits(10.0, 1)), 1.0, abs_tol=1e-6)  # far below: nominal

    # Equilibrium really is equilibrium.
    d0 = equilibrium_log2_difficulty(93.0, 27, pop, p)
    assert math.isclose(
        math.exp2(d0 + 27 - (93.0 + float(pop.log2_share_capability(27)))),
        p.pow_target_spacing,
    )

    # A steady chain holds target spacing and never moves the memory dial.
    res = simulate(SimConfig(n_blocks=8 * p.interval, seed=1))
    assert abs(res.interval.mean() / p.pow_target_spacing - 1.0) < 0.15
    assert res.ctx.min() == res.ctx.max() == BNG_MAJOR_WORK_CTX_SIZE_DEFAULT
    assert {e["dial"] for e in res.events} == {ENERGY, MEMORY}
    assert np.allclose(res.expected_interval[:11], p.pow_target_spacing)

    # The scripted probe forces the dial and nothing else.
    probe = simulate(SimConfig(n_blocks=8 * p.interval, seed=1, memory_rule="scripted",
                               scripted_steps={0: 2}))
    assert probe.ctx.max() == BNG_MAJOR_WORK_CTX_SIZE_DEFAULT + 2


if __name__ == "__main__":
    self_test()
    print("bng_dualpow: self-test OK")
