# Delta snapshots on disk

**Architecture.** A CTAM-side contract, not consensus — but consensus depends on it behaving. The
consumer-side pipeline is [`README.md`](README.md) §Specification; the reasoning that led here is
[`presync.md`](presync.md) §6.

---

## 1. The constraint this removes

One fact has done more damage to BNG's verification design than any other:

> A branch starts at the trunk's current state, never earlier.

It is why verification is parasitic on trunk position, why a verification lineage can be destroyed
mid-run by the trunk moving during **Initial Block Download** (IBD), why anything below the trunk needs either the rewind journal
or a full reset, and why "can we verify this fork?" keeps turning into "where does the trunk happen
to be right now?".

It is also not a policy. It is arithmetic: an overlay can only express `trunk XOR delta`. Reaching a
state *earlier* than the trunk requires the reverse delta, and the only place reverse deltas exist
today is the rewind journal — bounded, in memory, and paid for in retained overlay.

On-disk delta snapshots remove the constraint outright. If a branch can be seeded from a stored
delta, **verification decouples from trunk position entirely**, and both of the constraints above
stop existing.

## 2. The state model

- BNG never reads or writes the trunk directly. Every access goes through an overlay.
- An overlay is a sparse `HashMap<u32, bool>`: 32-bit address → flip bit.
- `read(a) = trunk(a) XOR overlay.get(a, false)`.

Because the stored value is a **flip** and not an assignment, composition is XOR — associative and
commutative. Therefore:

```text
state(h) = trunk XOR delta_1 XOR delta_2 XOR ... XOR delta_j
```

Order-independent. This is the property the whole design rests on, and it is worth stating as a
requirement rather than an observation: **a delta MUST be a flip mask, not a value map.** A
last-write-wins value map would make composition order-dependent and every navigation below would
need a total order rather than a set.

## 3. The proposal

- CTAM writes a delta to disk every **144 blocks**, contiguously — discrete snapshots, no gaps.
- Snapshots are **incremental** (the delta accumulated over that 144-block span), not cumulative
  dumps of the whole context.
- Seeking to a height means XOR-composing the spans between a known state and the target.

The incremental choice matters. A cumulative snapshot is bounded below by the context size, and the
context size is the dial GIP-0003 exists to ratchet **upward** — every `+1` doubles every future
cumulative snapshot. Incremental deltas have no such coupling: total storage is bounded by the number
of distinct addresses ever written, not by (context size × snapshot count).

Deltas are also expected to be **sparse** — mostly zeros, few ones — and therefore to compress well on
disk. That expectation is stated here as an expectation; see §9.

## 4. Why 144

144 is not a round number chosen for familiarity. It is chosen because it **divides the retarget
interval**:

| Multiple | Blocks | Meaning at 10-minute spacing |
|---|---|---|
| 144 × 1 | 144 | one day — the snapshot span |
| 144 × 7 | 1008 | `DifficultyAdjustmentInterval()` — one retarget week |
| 144 × 14 | 2016 | two weeks: one ENERGY epoch plus one MEMORY epoch |

The consequence is the whole point. Context-size transitions can occur **only** at retarget
boundaries — heights that are multiples of 1008. Since `144 | 1008`, every possible transition height
is also a snapshot boundary, so:

> **No 144-block span ever straddles a context-size transition.**

Within a span, `nBits` is fixed *and* `nMajorWorkCtxSize` is fixed. A span is therefore replayable on
a single overlay at a single context size — which is exactly the condition that the current
implementation throws on when it is violated
([`src/node/ctam_miner.cpp`](../../../src/node/ctam_miner.cpp), *"CTAM cannot rebuild a
verification lineage across an uncommitted context-size transition"*).

This holds regardless of week parity. Parity is derived from the parent's median time past, not from
height, so *which* boundary carries a memory step is timestamp-dependent — but every step still lands
on a multiple of 1008, and the alignment is unaffected.

## 5. Navigation

The primitives, sketched. Names are indicative; the shapes are the substance.

```text
SnapshotSave()               -> writes the current span's delta, returns {height, block_id, digest}
SnapshotSeek(height)         -> seeds an overlay at the nearest snapshot boundary <= height
SnapshotCompose([spans])     -> XOR of stored deltas, order-free
```

Two navigation modes fall out:

- **Backwards** — from the current trunk, compose the reverse of the spans between here and the
  target boundary. This is what makes a deep reorg cost `O(span + fork length)` rather than a full
  chain replay, and it is the operation the rewind journal approximates today at bounded depth.
- **Forwards, ahead of the trunk** — seed at a boundary and replay onward on an overlay, without
  moving or committing the trunk. This is the Stage 2 verification path in
  [`README.md`](README.md) §4.

Both are overlay operations. Neither mutates the trunk, and the write-discipline rule from
[`GIP-0003 architecture/11-write-discipline.md`](../archived/GIP-0003-dual-mining-difficulty/architecture/11-write-discipline.md)
is unaffected: verification still never moves the trunk.

## 6. What this makes possible, and what it does not

**Does:**

- Seeding a verification branch at any historical boundary, independent of trunk position — which
  dissolves the mid-run invalidation problem, since a lineage no longer cares where the trunk is.
- Deep reorgs at a cost independent of depth.
- Getting "a branch at context size *C*" for free where *C* occurred on our own chain, because the
  snapshot embodies the size it was taken at. This narrows, but does not close,
  [`README.md`](README.md) Open Question 2 — a fork extending past its own MEMORY boundary still
  needs a branch-local transition.
- Shrinking the rewind journal back toward its shallow setting. The deep journal is retained overlay
  in RAM; snapshots move that cost to disk, where it belongs. Trading RAM for disk is the right
  direction for this particular cost.

**Does not:**

- **Parallelise forward IBD.** Snapshots let you seek into states you have *already computed*. A
  peer's proposed chain has no snapshots because its states have never existed. Forward sync gains
  nothing.
- **Make verification cheap.** Seeking becomes cheap; the digest per header does not.
- **Resurrect `PRESYNC`.** See [`presync.md`](presync.md) §7.

## 7. Integrity — not optional

A branch seeded from a corrupted or tampered delta produces wrong digests, hence wrong block ids,
hence **silent consensus divergence**. This is the worst available failure mode precisely because
everything downstream continues to look correct.

- A snapshot MUST carry the block id at its boundary height.
- On load, the consumer MUST replay one known header from that boundary and compare the resulting
  digest against the block index before using the seeded state for anything.

One digest per snapshot load, and it converts a silent corruption into a loud one. Deltas are
individually small, so per-delta checksums are cheap on top of this and should be assumed.

## 8. Retention

Storage is bounded by distinct addresses written rather than by snapshot count, so a flat
keep-everything policy is far less alarming than it would be for cumulative dumps. It is still
unbounded in chain length, so the expected shape is a **thinning ladder**: keep every snapshot inside
the reorg horizon, every second beyond it, every fourth beyond that. Seek cost then degrades
gracefully with age, which is correct — deep history is needed only for rare operations.

Retention interval and rewind depth are **separate knobs** and must not be conflated. 144 is chosen
for its divisibility into the retarget interval; the rewind journal's depth answers a different
question and should be re-derived once snapshots exist rather than inherited.

## 9. Open questions

Numbered continuing from [`README.md`](README.md) §Open Questions, where items 1–3 are the CTAM
capability questions this document depends on. These are specific to the snapshot contract.

10. **Is a delta self-contained across processes?** Can it be written by one daemon, read by another,
    and XOR-composed without the producing process's in-memory state? If not, the contract is a much
    larger ask than it appears — this is the sharpest form of Open Question 1.
11. **Does a snapshot capture the context size**, or must it be recorded alongside? §6's
    "branch at size *C* for free" depends on the answer.
12. **What is a 144-block span's delta actually like** — how many set bits, and how well does it
    compress? §3 asserts sparsity as an expectation. Per
    [`CLAUDE.md`](../../../CLAUDE.md) this MUST be measured before it is relied on, and the
    rewind journal's per-entry retained-overlay figure is the obvious starting point.
13. **What is the disk budget per year**, once 12 is known, at both the current floor and a
    plausible future `nMajorWorkCtxSize`?
14. **Does `SnapshotSave` block mining or trunk advance?** A snapshot written every 144 blocks that
    stalls the trunk is a liveness problem wearing a storage costume.
