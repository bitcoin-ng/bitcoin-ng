# Energy vs. Memory: The Main Idea

A high-level companion to [plan.md](plan.md) and [test.md](test.md). No implementation detail —
just the idea.

## One proof-of-work, two prices

BNG blocks are mined with a single proof-of-work: CTA-SHA256 (`csha256`) over the block header,
a memory-hard hash executed against the CTAM server's retained context state. There is no
algorithm switching, ever.

What makes BNG different from Bitcoin is that the *cost* of that proof-of-work has **two
independent dimensions**, and both are committed in every block header:

| | Energy | Memory |
|---|---|---|
| Header field | `nBits` | `nMajorWorkCtxSize` |
| What it prices | **How many attempts** a block takes — the compact target the header digest must meet | **How expensive each attempt is** — the exponent of the memory context a miner must hold (`2^ctx_size` bytes, floor `2^27` ≈ 16 MiB) |
| Scarce resource | Electricity / hash throughput | RAM / retained state |
| Analogy | Bitcoin's difficulty, unchanged | A "weight" attached to every hash attempt |

Total mining cost is roughly *attempts × cost-per-attempt*. Bitcoin only has the first dial.
BNG has both.

## Why two dials

A single hardware-optimization axis (SHA256d ASICs) tends toward a monoculture. Pricing mining in
two currencies at once — joules *and* bytes — means:

- **No single optimization path wins forever.** An advantage in raw hashing can be rebalanced by
  the memory dimension, and vice versa.
- **Independent security levers.** The chain can respond to a hash-rate shock without touching
  memory requirements, and can raise the memory bar without repricing every hash.
- **Continuity.** `nBits` keeps the well-understood Bitcoin difficulty semantics, retarget
  arithmetic, and chainwork accounting. The memory dial is added *beside* it, not instead of it.

## Biweekly adjustment: one dial per week

Both dials being adjustable at once would couple them: a fast week would be ambiguous — was
hashing too cheap, or memory too small? GIP-0003 removes the ambiguity by alternating:

```text
week 1 (odd)   → energy adjusts:  nBits retargets, ctx size carries forward
week 2 (even)  → memory adjusts:  nMajorWorkCtxSize retargets, nBits carries forward
week 3 (odd)   → energy again ...
```

- Week parity comes from the **parent block's median time past** — not from the candidate's
  timestamp, so miners can't game which week a block lands in.
- Each dial's retarget looks only at how fast blocks arrived, exactly like Bitcoin's: too fast →
  difficulty up, too slow → difficulty down.
- Hence *biweekly adjustment per difficulty*: each dial gets adjusted every other week, and in any
  given week exactly one dial can move.

## Same speed limit as Bitcoin

Both dials obey Bitcoin Core's jump limit: the observed timespan is clamped to
`[target/4, target×4]`, so **difficulty moves at most 4× per adjustment**, in either direction.

The two dials just express that bound in their own units:

- `nBits` is a compact target → the target shrinks/grows by at most 4× (Bitcoin's rule, verbatim).
- `nMajorWorkCtxSize` is a base-2 exponent → 4× = `log2(4)` = **±2 exponent steps** per
  adjustment, never below the floor of 27.

Same rule, two representations. A miner watching either dial gets the same guarantee Bitcoin
gives: no adjustment can ever move the goalposts more than 4× at once.

## Status

Mining and validation with both header fields already work end-to-end (GIP-0004). Today `nBits`
already retargets; `nMajorWorkCtxSize` is pinned at its floor. GIP-0003 is the step that makes
the second dial move — see [plan.md](plan.md) for the delta and [test.md](test.md) for how the
two adjustment cases are captured in tests.
