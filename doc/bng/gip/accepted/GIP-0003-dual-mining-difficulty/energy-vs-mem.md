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
- The dial that is not adjusting is **frozen**, not merely uncontested: in a memory week `nBits` is
  copied from the parent even at a retarget boundary, and vice versa. Neither dial ever moves
  continuously.

## Memory is priced per epoch, energy per block

Chainwork — the number chain selection compares — is computed from `nBits` alone, exactly as in
Bitcoin. `nMajorWorkCtxSize` deliberately adds nothing to it.

That is not an omission. `nBits` states a per-attempt success probability, so a single block does
carry its own expected cost. Memory says how much each attempt *costs*, which no single block can
express — there is nothing to average against, and any per-block conversion would be an invented
exchange rate between joules and bytes sitting right on the chain-selection path.

Memory acts in aggregate instead, and needs no extra machinery to do it: raise the exponent by 1 or
2 steps and every attempt becomes 2× or 4× more expensive, so the network's effective mining power
drops by that factor. Blocks slow down, and the next energy week reads that slowdown straight out
of the timings — averaged over the whole period and every miner at once.

## Same speed limit as Bitcoin

Both dials obey Bitcoin Core's jump limit: the observed timespan is clamped to
`[target/4, target×4]`, so **difficulty moves at most 4× per adjustment**, in either direction.

The two dials just express that bound in their own units:

- `nBits` is a compact target → the target shrinks/grows by at most 4× (Bitcoin's rule, verbatim).
- `nMajorWorkCtxSize` is a base-2 exponent → 4× would be `log2(4)` = ±2 exponent steps, but the
  memory dial deliberately halves that: the step is capped to **`{-1, 0, +1}`**, so per-attempt
  memory cost moves by at most 2× per adjustment, never below the floor of 27
  ([`plan.md` §5.3](plan.md), D7).

Same rule, two representations. A miner watching either dial gets the same nominal guarantee
Bitcoin gives: no adjustment moves the goalposts more than 4× at once.

That guarantee is about the *nominal* step, and it is weaker than it looks on the memory side.
`nBits` prices miners; `nMajorWorkCtxSize` also *excludes* them — anyone who cannot hold a
`2^m` context stops mining entirely. So a memory step costs the network its nominal factor
plus whatever share of the miners it evicts, and the [model](model/) puts a `+2` step taken
across a typical population at **5.6× rather than 4×** — more than one energy retarget, itself
clamped at 4×, can undo. See [model/README.md](model/README.md).

The bound is shared, but the *granularity* is not, and that difference is real. `nBits` is
continuous — 1.5× too fast means 1.5× harder. The memory exponent only moves in whole steps, so it
has a **dead zone**: anything inside 2× either way leaves it untouched. It reacts to gross moves,
not to drift — which is the intent, not a shortcoming. Block timing is the signal for both dials
([plan.md](plan.md) §2, §5.3).

## Both dials are frozen *within* a period, not just within a week

The freezing described above is stronger than "one dial per week", and the stronger form
matters for validation, so it is worth stating plainly:

**Neither dial normally moves between retarget boundaries.** Away from a boundary,
`GetNextWorkRequired` returns the parent's `nBits` and `GetNextCtamMajor` returns the parent's
`nMajorWorkCtxSize`, unchanged; the exception is per-block `nBits` on min-difficulty networks
during an ENERGY week. `nMinorWorkRounds` is a consensus constant and never moves.

The resulting invariant is branch-period constancy. A boundary computes its tuple from
branch-local history, including its retarget window and parent median-time-past. Descendants
sharing that boundary state then carry the tuple unchanged until the next boundary. Forks in
the same numbered period may differ if they crossed it through different boundary blocks.

That narrower property still lets the current chain tip supply the tuple for a connecting
header batch once the node proves that the whole batch is inside the tip's period and that its
known first parent shares the tip's period-boundary ancestor. See
[`unified-pow-check.md` §6.1](unified-pow-check.md) for the exact eligibility test and safe
cannot-prefilter cases.

## Status

Mining and validation with both header fields already work end-to-end (GIP-0004). Today `nBits`
already retargets; `nMajorWorkCtxSize` is pinned at its floor. GIP-0003 is the step that makes
the second dial move — see [plan.md](plan.md) for the delta and [test.md](test.md) for how the
two adjustment cases are captured in tests.
