# 00 — Two dials: energy and memory

**Normative (concept).** The model and why it has this shape. The rules themselves are
[`01-retarget-schedule.md`](01-retarget-schedule.md); the arguments are
[`../rationale/decisions.md`](../rationale/decisions.md).

---

## One proof-of-work, two prices

BNG blocks are mined with a single proof-of-work: CTA-SHA256 (`csha256`) over the block header, a
memory-hard hash executed against the CTAM server's retained context state. **There is no algorithm
switching, ever.**

What makes BNG different from Bitcoin is that the *cost* of that proof-of-work has **two independent
dimensions**, and both are committed in every block header:

| | Energy | Memory |
|---|---|---|
| Header field | `nBits` | `nMajorWorkCtxSize` |
| What it prices | **How many attempts** a block takes — the compact target the header digest must meet | **How expensive each attempt is** — the exponent of the memory context a miner must hold (`2^m` bytes, floor `2^27` ≈ 16 MiB) |
| Scarce resource | Electricity / hash throughput | RAM / retained state |
| Analogy | Bitcoin's difficulty, unchanged | A "weight" attached to every hash attempt |

Total mining cost is roughly *attempts × cost-per-attempt*. Bitcoin only has the first dial. BNG has
both, **and chain selection prices both** ([`05-chainwork.md`](05-chainwork.md)).

## Why two dials

A single hardware-optimisation axis (SHA256d ASICs) tends toward a monoculture. Pricing mining in two
currencies at once — joules *and* bytes — means:

- **No single optimisation path wins forever.** An advantage in raw hashing can be rebalanced by the
  memory dimension, and vice versa.
- **Independent security levers.** The chain can respond to a hash-rate shock without touching memory
  requirements, and can raise the memory bar without repricing every hash.
- **Continuity.** `nBits` keeps the well-understood Bitcoin difficulty semantics and retarget
  arithmetic. The memory dial is added *beside* it, not instead of it.

## Biweekly adjustment: one dial per week

Both dials being adjustable at once would couple them: a fast week would be ambiguous — was hashing
too cheap, or memory too small? GIP-0003 removes the ambiguity by alternating:

```text
week 1 (odd)   → energy adjusts:  nBits retargets, ctx size carries forward
week 2 (even)  → memory adjusts:  nMajorWorkCtxSize retargets, nBits carries forward
week 3 (odd)   → energy again ...
```

- Week parity comes from the **parent block's median time past** — not the candidate's timestamp, so
  miners cannot game which week a block lands in.
- Each dial's retarget looks only at how fast blocks arrived, exactly like Bitcoin's: too fast →
  difficulty up, too slow → difficulty down.
- Hence *biweekly adjustment per difficulty*: each dial is adjusted every other week, and in any
  given week exactly one dial can move.
- The dial that is not adjusting is **frozen**, not merely uncontested: in a memory week `nBits` is
  copied from the parent even at a retarget boundary, and vice versa.

## Two signals, one measurement

Both dials read the same thing — how fast blocks arrived — and that is deliberate. There is no
second telemetry channel, no memory-utilisation signal, and no growth accumulator. Block timing is
the only observable the chain has, and both dials are controllers over it.

The difference is in what each one does about it. Energy reprices attempts continuously; memory
reprices them in whole factor-of-two steps, and only when the timing is off by at least that much.

## Same nominal speed limit as Bitcoin

Both dials obey Bitcoin Core's jump limit: the observed timespan is clamped to
`[target/4, target×4]`, so difficulty moves at most 4× per adjustment in either direction. The two
just express that bound in their own units:

- `nBits` is a compact target → the target shrinks or grows by at most 4× (Bitcoin's rule, verbatim);
- `nMajorWorkCtxSize` is a base-2 exponent → 4× would be ±2 exponent steps, but the memory dial
  deliberately halves that. The step is capped to **`{-1, 0, +1}`**, so per-attempt memory cost moves
  by at most 2× per adjustment, never below the floor of 27.

**That guarantee is weaker than it looks on the memory side, and the cap is why.** `nBits` *prices*
miners; `nMajorWorkCtxSize` also *excludes* them — anyone who cannot hold a `2^m` context stops
mining entirely. So a memory step costs the network its nominal factor **plus whatever share of the
miners it evicts**. The [model](../analysis/model/README.md) puts a `+2` step taken across a typical
population at **5.6× rather than 4×** — more than one energy retarget, itself clamped at 4×, can
undo. Two `+1` steps reach the same exponent with the same total eviction, but no single step
exceeds what one energy week can absorb.

## The granularity is not shared, and that is the point

The bound is shared; the granularity is not. `nBits` is continuous — 1.5× too fast means 1.5×
harder. The memory exponent moves only in whole steps, so it has a **dead zone**: anything inside 2×
either way leaves it untouched.

It reacts to gross moves, not to drift, and that is the intent rather than a shortcoming. The model
measures period timespans on a steady chain as sitting 15σ from the nearest step boundary — roughly
one crossing per 10⁵² periods. The dead zone is not merely wide; in normal operation it is
unreachable.

## Both dials are frozen *within* a period, not just within a week

The freezing above is stronger than "one dial per week", and the stronger form is what validation
depends on, so it is worth stating plainly.

**Neither dial normally moves between retarget boundaries.** Away from a boundary,
`GetNextWorkRequired` returns the parent's `nBits` and `GetNextCtamMajor` returns the parent's
`nMajorWorkCtxSize`, unchanged. The one exception is per-block `nBits` on min-difficulty networks
during an ENERGY week. `nMinorWorkRounds` is a consensus constant and never moves.

The resulting invariant is **branch-period constancy**, not global height constancy. A boundary
computes its tuple from *branch-local* history — its retarget window and its parent's median time
past — and descendants sharing that boundary state carry the tuple unchanged until the next one.
Two forks in the same numbered period may hold different tuples if they crossed it through different
boundary blocks.

That narrower property is still enough to let the active tip supply the tuple for a connecting
header batch, once the node has proved the batch lies inside the tip's period *and* that its known
first parent shares the tip's period-boundary ancestor. The exact eligibility test and the cases
where the honest answer is *cannot tell* are in [`07-p2p-headers.md`](07-p2p-headers.md).

## Where the model is weakest

Stated here rather than left to be discovered:

- **At the floor the memory dial cannot step down**, so a memory week's boundary adjusts nothing and
  is not handed to the energy dial. On a chain running uniformly slow this can strand recovery for a
  long time — the model's worst measured phase was ~4 years. It is a cadence problem, not a step-size
  one ([`../STATUS.md`](../STATUS.md) C-02).
- **Pricing memory in chainwork strengthens a centralisation pressure**: a RAM-rich miner both evicts
  competitors and now scores double weight per step. Accepted knowingly, with the step cap — not the
  chainwork formula — as the lever if it proves too strong ([`05-chainwork.md`](05-chainwork.md) §6).
- **Smooth capability growth leaves the memory dial inert.** The model finds it first fires somewhere
  between 32 and 48 bits of capability growth per year. Energy absorbs ordinary growth; memory is a
  shock instrument.
