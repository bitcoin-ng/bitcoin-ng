# Header presync: what was lost, and what can replace it

**Analysis.** Non-normative. The normative pipeline is
[`README.md`](README.md) §Specification; this document is the derivation behind it.

Supersedes [`GIP-0003 analysis/presync.md`](../archived/GIP-0003-dual-mining-difficulty/analysis/presync.md),
which was written while `HeadersSyncState` still existed and describes it in the present tense.

---

## 1. The threat, stated precisely

Not invalid headers. Those were always rejected cheaply. The problem is headers that are
**individually valid by every rule checkable locally, yet belong to a chain nobody worked on.**

An attacker starts at genesis, rides the difficulty transition rule *downward* — the 4×-per-boundary
bound is symmetric — reaches minimum difficulty, and mints headers at near-zero cost. Each one passes
standalone proof-of-work. A fresh node has no chain of its own to measure against, so it has no basis
to reject any of them, and each accepted header becomes a `CBlockIndex` in RAM.

The structural point, which is what makes the problem hard: **the property separating junk from real
is not a per-header property.** It is cumulative work — a whole-chain property. And the only way to
learn a chain's cumulative work is to receive the chain. To decide whether to store it, you must
first receive it.

## 2. Core's answer, and why the parameters are what they are

Receiving is cheap (bandwidth); *storing* is expensive (RAM, index entries). Separate them: **receive
the chain, don't store it, just count.**

That is `PRESYNC`. Stream headers, accumulate `GetBlockProof(nBits)`, discard. Per-peer memory stays
flat no matter how long the offered chain is. A non-full `headers` message means the peer's chain has
ended without clearing the bar, and the whole sync is dropped.

**The problem the trick creates.** Having discarded the headers, you must ask for them again. Nothing
binds the peer to answering the same way twice. So the attack becomes: serve the *real* honest chain
in pass 1 — public data, free to relay, obviously clears the threshold — then serve garbage in pass 2,
when the decision has already been made.

**The tie.** During pass 1, at pseudorandom heights, store one bit: `SaltedHash(header.GetHash()) & 1`.
During pass 2, recompute at the same heights and compare. The heights are secret (a per-sync random
offset), the hasher is salted per object, and the object is explicitly destroyed on completion so a
salt is never reused across syncs. Each bit is 50/50, so *k* commitments make a chain swap succeed
with probability 2⁻ᵏ.

**Why 632 and 15009.** These are one joint optimisation over three budgets:

| Budget | Governed by | Effect |
|---|---|---|
| Temporary memory (pass 1) | commitment period `632` | one bit per 632 headers — a 10M-header chain costs ~2 KB |
| Security | number of bits accumulated | 2⁻ᵏ, but *k* grows only as the stream proceeds |
| Permanent memory at risk | redownload buffer `15009` | a header is released only once 15009 more sit on top of it — ≈23.7 bits ≈ 2⁻²⁴ |

The buffer exists because at the *start* of pass 2 almost no commitments have been checked yet, so an
early header would otherwise be nearly unprotected. Separately, `m_max_commitments` bounds the whole
thing: the MTP rule caps an honest chain at 6 blocks/sec, so anything longer than
`6 × (now − chain_start MTP + 2h)` cannot be consensus-valid and aborts the sync.

**What pass 1 actually checked** was deliberately minimal: hash linkage to the previous header, that
`nBits` did not move more than 4× at a boundary, and the work accumulation itself. The difficulty
bound is the load-bearing one — without it a single header declares an enormous target and claims a
universe of work. Forcing a ramp means claiming large work *requires emitting a long chain*, which
costs bandwidth and runs into `m_max_commitments`.

And the proof-of-work check itself happened *before* `headerssync`, in `CheckHeadersPoW`. That is
what made the accumulator mean anything: each unit of claimed work was backed by expenditure at
whatever difficulty was claimed, and the ramp rule bounded how fast the claim could rise.

## 3. Why none of it survives, ranked

The four properties are tabulated in [`README.md`](README.md) §Motivation. What matters here is that
they do not fail equally.

**P2 (context-free naming) fails, but is recoverable.** The commitment bit is taken over
`header.GetHash()`, which no longer exists. But the bit does not need to be over the *block id* — any
context-free binding to the header bytes works, and `GetHeaderPreimageId`
([`src/primitives/block.h`](../../../src/primitives/block.h)) is exactly that. **Commitments are
not the blocker.** It is worth saying so explicitly, because the header-format change is the most
visible break and therefore the one most likely to be mistaken for the fatal one.

**P3 (statelessness) is the deep failure.** `PRESYNC`'s entire economy is "receive without storing".
But verifying header *N+1* requires CTAM state replayed to header *N*, which requires every ancestor.
The state you would have to retain in order to verify is precisely the state `PRESYNC` exists to
avoid retaining. Verification *is* storage. There is no version of stream-check-discard.

**P1 and P4 then decide what is left.** Because verification is not cheap, a BNG phase 1 could only
accumulate *claimed* work — free to fabricate. A two-pass protocol costing 2× bandwidth to produce an
unbacked number is worse than one pass. That is the real reason the deletion holds, and it is a
stronger reason than "the hash function changed".

## 4. What "cheap" can still buy

In Core, cheap bought **actual proof of work**. In BNG the most cheap can ever buy is **schedule
plausibility**: that the claimed `{nBits, nMajorWorkCtxSize, nMinorWorkRounds, nHeight, nTime}`
sequence is one the consensus rules could have produced from an anchor we already trust.

That is a genuinely weaker property and should be named honestly. What it converts the attack into:
*you may still fabricate any work total for free, but you must emit a chain long enough for the
honest schedule to have plausibly reached that difficulty.* The attacker's cost becomes linear in
bandwidth rather than zero. It is not proof that anything was spent.

## 5. The envelope, and where it terminates

What makes schedule plausibility useful is that **neither dial moves freely**:

- `nBits`: at most 4× per retarget boundary, both directions (the timespan clamp in
  [`src/pow.cpp`](../../../src/pow.cpp)).
- `nMajorWorkCtxSize`: at most ±1, only at a MEMORY retarget, floor 27.

So from a trusted anchor you can compute an **upper envelope** on per-block work for every future
height, with no verification at all.

**The sign is informative.** The memory step is `+1` when the observed timespan is *short* and `−1`
when it is long. A chain whose memory dial is ratcheting down is therefore self-reporting, in a field
we read for free, that it produces blocks below target rate. And it can only ratchet back up at +1
per MEMORY retarget — so a fork sitting *D* steps below us on that dial needs on the order of
`D × 2 × DifficultyAdjustmentInterval()` blocks merely to reach parity.

**The strong form is a punishable check, not a decline.** Given a trusted anchor and a target work
*W*, the rate limits give a computable **minimum number of blocks** any chain needs to reach *W*. A
batch claiming to have reached *W* in fewer blocks is provably lying about its schedule — provably,
because the bound came from our anchor and not from anything the peer said. This is strictly stronger
than `PermittedDifficultyTransition`, which compared only *adjacent* pairs and was therefore blind to
ramp patterns that are locally legal at every step and globally impossible.

**Where it terminates, and where it does not.** This distinction must not be blurred:

- **Shallow forks** — bounded headroom, so the envelope integrated over plausible remaining length
  genuinely cannot reach our chainwork. The verdict is *permanent*: decline once, cache, never
  revisit. This is the common case and where the mechanism pays.
- **Deep fork points** — the envelope grows like `4^(H / interval)`, superexponential in *H*, and the
  natural length bound (the MTP rule) permits enormous chains from an old fork point. Here it is not
  a proof but a **budget**: "you cannot beat us within the next *N* headers", where *N* is a
  bandwidth policy value. Still useful — it turns a per-batch decision into a per-peer ledger that
  only shrinks — but it is not convergence and must not be described as such.

## 6. The overlay model, and what it changes

BNG never reads or writes the CTAM trunk directly. Every access goes through an overlay: a sparse
`HashMap<u32, bool>` of address → flip bit, where `read(a) = trunk(a) XOR overlay.get(a, false)`.

Three consequences that explain constraints previously treated as axioms:

- **Creating a branch is allocating an empty map.** Arguments from branch-creation cost are invalid.
- **"A branch cannot express a state earlier than the trunk" is arithmetic, not policy.** An overlay
  can only express `trunk XOR delta`; reaching backwards requires the reverse delta, which is what
  the rewind journal stores. The journal is not a separate mechanism — it is reverse overlays.
- **Trunk movement invalidating branches explains itself.** Deltas are diffs against a specific
  trunk; move it and every outstanding delta is nonsense.

**On parallelism, two distinct things:**

- *Across candidates* — many overlays over one trunk, each a small sparse map. Verifying several
  peers' batches, or several competing forks, concurrently is just several HashMaps. This is already
  the model and is genuinely parallel.
- *Within one chain* — this is **not** a sequentiality argument, as an earlier draft of this analysis
  claimed. XOR composition of deltas is associative and commutative, so *combining* spans is
  order-free; only *computing* a span's delta depends on earlier spans, and only where its reads land
  on addresses they wrote. It is a **read-set / write-set** question, and the overlay is the write set,
  already enumerated. That makes speculate-then-check-conflicts the natural shape. Whether it pays
  turns on the ratio of a block's delta size to the full context, which is
  [`README.md`](README.md) Open Question 8 and must be measured.

## 7. What no amount of this fixes

- **Forks below the trunk.** Everything above is forward-only from an anchor. Reaching a fork point
  below the trunk needs the rewind journal or the snapshot navigation in
  [`delta-snapshots-on-disk.md`](delta-snapshots-on-disk.md).
- **Honest IBD throughput.** Snapshots make *seeking* cheap, not *verifying* cheap. It is still one
  digest per header on the honest path. Nothing here improves that number.
- **The counting economy.** `PRESYNC` needed "count without paying". Nothing restores it.

## 8. The trade, stated plainly

| | Core `PRESYNC` | BNG staged pipeline |
|---|---|---|
| Bandwidth, junk chain | 1× | 1× |
| Bandwidth, honest chain | **2×** | 1× |
| Verification cost, junk | 0 | **1 digest**, then punish |
| Verification cost, honest | ~free | **1 digest per header** |
| Accumulator backed by | claimed work, PoW-checked per header | nothing counted until proven |

The last row is the one that matters. Core's accumulator counted work on headers with individually
valid PoW that were nonetheless on a chain nobody built. BNG counts nothing until a digest exists,
and an attacker cannot produce a passing digest without doing real work at a difficulty **we derived
from an anchor we trust** — so they cannot dial difficulty down faster than the retarget rules
permit.

That is a *stronger* guarantee than `PRESYNC` offered, not a weaker one. The cost did not disappear;
it **moved** — from the security of the fresh node to the throughput of honest IBD. Which is why
Open Question 7 is the number this whole design rides on, and why it is a measurement rather than an
argument.
