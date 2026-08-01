# Block height in the BNG header (`nHeight`)

Status: **implemented** — the header field (§3, §5, Phases 1–4 and 6–8) landed first; see
[ChangeLog.md](ChangeLog.md) §1.6, §2.3 and §3. The CTAM rewind window (§4, Phases 0 and 5)
followed in **CTAM 0.6.0** (2026-08-02): `DEFAULT_REWIND_HISTORY_DEPTH` and `ctam/config.toml`
are 288, a new `--rewind-history-depth` flag overrides the config key, and regtest pins it back
to 16 (§4.3). See ChangeLog.md §6.1. The compaction fixes of §4.2.1 remain deliberately
deferred — now *recommended before mainnet* rather than "whenever it starts to matter", because
the measured per-entry cost (§4.2.3) is 6.4× the estimate.

Adds a 4-byte absolute block height to the BNG block header and raises the CTAM rewind window
from 16 to 288 committed blocks. The two changes are proposed together because they serve the
same goal — making a header self-describing enough that network synchronisation and reorg
reconciliation stop depending on a fully materialised block index — and because the second one is
only worth having once the first one exists.

Read [energy-vs-mem.md](energy-vs-mem.md) for the two-dial model this sits inside,
[unified-pow-check.md](unified-pow-check.md) for the validation argument it modifies, and
[only-partial-anti-DoS.md](only-partial-anti-DoS.md) for what a header prefilter is and is not
allowed to conclude.

---

## 1. Summary

| | Before | After |
|---|---|---|
| Header fields | 9 | 10 (`nHeight`, `uint32_t`) |
| Header size | 115 bytes | 119 bytes |
| Nonce offset | 111 | 115 |
| Height of a header | only via the connected parent's `CBlockIndex::nHeight` | read directly off the header (as a *claim*, §2.2) |
| CTAM `rewind_history_depth` | 16 | 288 (Core's `MIN_BLOCKS_TO_KEEP`, §4.1) |

The header carries the absolute height, full width. There is no encoding, no epoch, and no
decode step: `header.nHeight` *is* the height the block claims to be at. `uint32_t` covers
4,294,967,296 blocks ≈ 81,700 years at a 10-minute target, so it never wraps and no wrap
handling exists anywhere in this spec.

**Naming.** The C++ member is `nHeight`, matching the `n`-prefix convention of every other scalar
in `CBlockHeader` and matching `CBlockIndex::nHeight`, which holds the identical quantity — so
`block.nHeight == pindexPrev->nHeight + 1` reads as what it is. The RPC and Python-framework name
is `height`.

---

## 2. Motivation

### 2.1 What the field buys

**M1 — a batch of headers knows its own position before it connects.** Today
`GetBranchPeriodWorkRequirementsForHeaderBatch` (`src/pow.cpp:256`) can only supply a trusted
`WorkRequirements` tuple when the batch's first parent is already in the block index, because
height is derived as `first_parent->nHeight + 1` (`src/pow.cpp:270`). Every other batch falls
through to *cannot prefilter*, and its work requirement is only established later in
`ContextualCheckBlockHeader`. With a claimed height in the header the node can compute the
batch's claimed retarget period and week parity immediately, and decide whether one of *its own*
trusted tuples applies to that period — without trusting the claim for anything else (§5.2).

**M2 — the CTAM correspondence is readable off the header.** CTAM's trunk checkpoints and its
rewind journal entries are keyed by `(height, block_hash)` (`CommittedBranchState`,
`ctam/src/state/store.rs:88`). BNG currently has to reach into the block index to name the height
it is asserting to the daemon. A header that carries its own height can form its own commit and
rewind preconditions, and the runway arithmetic in `src/node/ctam_sync.cpp:349`
(`distance > status.rewind_usable_depth`) becomes a subtraction over two header-visible numbers.

**M3 — ancestry answers get cheaper.** "Is X an ancestor of Y" currently means walking or
skip-listing the index. With heights on both headers the *disqualifying* half of that question
(`X.nHeight >= Y.nHeight` ⇒ not an ancestor) is one comparison on two header fields, and the
affirmative half still needs the index but starts at a known depth. The same applies to GIP-0009's
history MMR: the MMR leaf index of a block *is* its height, so an inclusion proof becomes
checkable against the header alone rather than against the header plus a height lookup.

**M4 — the reorg runway becomes usable.** §4.

### 2.2 What it does not buy

The field is a *claim*, not a proof. A peer can put any value in it. Nothing in §5 may treat the
claim as authoritative:

- Height for **consensus** always comes from the connected parent (`pindexPrev->nHeight + 1`).
  The header field is checked *against* that, never used *instead* of it.
- The work requirement is derived from the parent, so a low claimed height cannot buy a lower
  difficulty. It can only buy a rejection.
- For an unconnected header the claim is unverifiable and stays unverifiable until it connects.
  Acting on it is bounded work spent on a guess, never an acceptance decision.

Widening the field to 32 bits removed the *decode* ambiguity, not the *trust* question. Those are
different problems and only the first one is gone: `header.nHeight` is now unambiguous about what
the peer said, and says nothing about whether the peer is honest.

#### Doesn't the CTA-SHA256 round-trip prove the peer is not lying about the height?

It binds the field, but not where the field is used, and the asymmetry is worth stating because
it is the reason §5.2b exists in the shape it does.

`nHeight` is inside the hashed payload, so a lying header cannot be produced by relabelling an
existing valid block — that changes the digest, which then almost certainly misses the target.
A peer that wants us to *accept* a false height must re-mine at the lie, at full cost.

But the round-trip is unavailable in exactly the case where the claimed height is useful:

- **Connected header** — CTAM verification needs the parent's height, hash, context size and
  branch state ([ChangeLog.md](ChangeLog.md) §2.4), all of which we have. But so does §5.1, which
  settles the height deterministically and for free *before* the daemon is called. The round-trip
  tells us nothing about height that the parent had not already told us.
- **Unconnected header** — there is no parent state to verify against, so no round-trip runs at
  all; CTAM answers `BRANCH_STATE_MISMATCH`, *cannot tell*. The attacker pays nothing to feed us
  a mis-stated height here, because nothing is checking it yet.

So proof-of-work binds the field for **acceptance**, never for the **unverified read** — the
unverified read happens precisely in the region where proof-of-work is uncheckable. That is why
a §5.2b prefilter failure must never call `Misbehaving()`: the failure is consistent with an
honest peer whose batch we simply cannot place yet.

### 2.3 Why 32 bits

Decided; recorded here so it is not relitigated. At a 10-minute target:

| width | bytes | header size | wrap period |
|---|---|---|---|
| `uint16` | 2 | 117 | 65,536 blocks ≈ 1.25 years |
| `uint24` | 3 | 118 | 16,777,216 blocks ≈ 319 years |
| `uint32` | 4 | **119** | 4,294,967,296 blocks ≈ **81,700 years** |

A 16-bit wrapping field would have saved 2 bytes per header — 1.7% of header bandwidth instead of
3.5%, or 2 MB on a 1M-block headers sync — at the cost of a height-epoch counter, a nearest-wrap
decode with a ±32,768-block validity window, an "advisory only" fence around every consumer of the
decoded value, and a class of tests that can only be written against synthetic chains because
mining a real wrap is infeasible. `uint24` would have removed the wrap for one byte instead of two
but needs a hand-rolled serialiser, since Core has no `uint24` and `SERIALIZE_METHODS` would need
a custom wrapper.

Four bytes buys a field with no encoding at all. That is the whole justification: the spec below
is roughly a third shorter than the 16-bit version, and every consumer reads one number.

### 2.4 Relationship to BIP34

BIP34 already puts the absolute height in the coinbase scriptSig, enforced as `bad-cb-height`
(`src/validation.cpp:4356`). That is a *block* commitment: it needs the full block, so it is
useless during headers sync, which is exactly where M1–M4 need the height. The two coexist and
must agree (§5.3).

---

## 3. Specification

### 3.1 Header layout (BNG header v2)

```text
offset  size  field
     0     4  nVersion              int32_t
     4    32  hashPrevBlock         uint256
    36    32  hashMerkleRoot        uint256
    68    32  hashHistoryMMRRoot    uint256
   100     4  nTime                 uint32_t
   104     4  nBits                 uint32_t
   108     2  nMajorWorkCtxSize     uint16_t
   110     1  nMinorWorkRounds      uint8_t
   111     4  nHeight               uint32_t   <-- new
   115     4  nNonce                uint32_t
   ---   119  total
```

```c++
static constexpr size_t BNG_HEADER_V2_SIZE = 119;
static constexpr size_t BNG_HEADER_V2_NONCE_OFFSET = 115;
```

All fields little-endian, as today.

**Placement rationale.** `nHeight` goes after the work fields and before `nNonce` so that the
nonce stays the trailing 4 bytes of the payload. CTAM mining mutates a 4-byte window at
`nonce_offset` (`src/crypto/ctam_mining.cpp:36`, `ctam/src/server/rest/mining.rs:136`); keeping
that window trailing means the daemon side changes by exactly one number it is already given on
every request. Placing the field next to `hashPrevBlock` — grouping the two "position in the
chain" fields — was considered and rejected: it shifts six offsets and buys nothing.

### 3.2 Field semantics

For a block `B` at height `H(B)`:

```text
B.nHeight == H(B)
```

Genesis is `nHeight = 0`. That is the entire encoding.

The wire type is `uint32_t`; `CBlockIndex::nHeight` remains `int`, as in Core. The two meet only
through the equality check in §5.1, which casts explicitly. No arithmetic mixes them.

---

## 4. CTAM rewind window: 16 → 288

### 4.1 Why 288

`rewind_history_depth` defaulted to 16 (`ctam/config.toml:5`,
`DEFAULT_REWIND_HISTORY_DEPTH` in `ctam/src/state/machine.rs`). Sixteen blocks is ~2.7 hours of
reorg runway. Past it, `EnsureCtamAlignedTo` cannot rewind to the fork point and falls back to
reset-and-replay from genesis (`src/node/ctam_sync.cpp:125`).

*Both defaults are now 288, shipped in CTAM 0.6.0. The rest of this section is the argument that
produced that number; it is kept as the reasoning of record.*

**288 is Bitcoin Core's number, adopted deliberately rather than invented here.**

```c++
/** Block files containing a block-height within MIN_BLOCKS_TO_KEEP of ActiveChain().Tip()
    will not be pruned. */
static const unsigned int MIN_BLOCKS_TO_KEEP = 288;   // src/validation.h:73-74
```

288 blocks is **two days** at a 10-minute target (144 blocks = one day). Core sizes retention
constants in wall-clock time, not in powers of two — 144 = a day, 288 = two days, 2016 = two
weeks, and GIP-0003's own 1008 = one week. 256 would be 1.78 days and would mean nothing. The
same 288 appears again as `NODE_NETWORK_LIMITED_MIN_BLOCKS` (`src/net_processing.cpp:154`), the
window a pruned node promises to serve, with BIP159 advising peers to rely on only ~144 of it as
a reorg buffer.

What 288 answers in Core is exactly the question this window asks: *how far back does a node stay
self-sufficient before it has to go get help?* Matching it means the number carries an argument
we did not have to make up, and that the BNG rewind runway and the Core prune runway fail at the
same depth instead of at two unrelated ones.

**Why a window at all, given that exceeding it is not a catastrophe.** It is not. Core's own
answer to a reorg deeper than 288 is to re-fetch the blocks from peers; nothing is corrupted and
no state is lost. Ours is better still: the CTAM trunk is a derived cache, never authoritative
([persistence-n-reconciliation.md](persistence-n-reconciliation.md), Contract #1), and every
header is already in the block index, so exceeding the window costs local recompute and no
network at all.

So the argument for enlarging it is **asymptotic, not a benchmark**: inside the window,
reconciliation is `O(fork depth)`; outside it, `O(chain length)`. Rewinding is itself a cheap
operation — the objection is not that any individual round-trip is slow, it is that the work stops
being proportional to the reorg and becomes proportional to the whole chain. 288 keeps every
reorg that realistically occurs on the proportional path.

**Deeper windows were rejected.** 2048 (≈ two retarget periods, 14 days) was considered and
dropped: reorgs of that depth do not occur, the fallback beyond the window is recompute rather
than loss, and retaining 128× the journal entries is a permanent memory and persistence cost paid
to avoid a fallback that would be better fixed directly (§4.6).

### 4.2 What it costs, and what has to be measured

Per [CLAUDE.md](../../../../../CLAUDE.md), cost claims here are stated as *unmeasured* until they
are measured. Three costs; the first and third have since been measured (§4.2.3):

- **Retained overlays — accepted as-is for now.** Each journal entry is a `CommittedBranchState`
  (`ctam/src/state/store.rs:88`) holding the branch overlay for one block. 288 entries is **18×**
  today's retention, estimated at **~80 MiB** in §4.2.1 and **measured at ~510 MiB** in §4.2.3.
  That is a fixed additive cost, flat in both chain length and context size, and the decision at
  this phase is to **pay it and keep the representation simple** rather than compact the structure
  now. §4.2.1 costs the compaction options for later; §4.2.3 is the reason to expect them to be
  taken sooner than "whenever".
- **Backing drift — no longer load-bearing at 288.** CTAM-0006 pins backing at `2^(live + drift)`
  where `drift` is the largest upward context-size swing inside the window, capped by
  `max_backing_drift_bits` (default 2, `ctam/config.toml:7`). A 288-block window is **shorter than
  one 1008-block retarget period**, so it can straddle at most one boundary and therefore at most
  one memory adjustment: `drift ≤ 1` on mainnet, strictly inside the existing cap. This is a
  concrete advantage of 288 over 2048, where two adjustments fit and the cap became binding.
  BNG should still read `rewind_usable_depth` rather than the configured
  `rewind_history_depth` — `src/node/ctam_sync.cpp:349` already does — but it is now slack rather
  than a routine constraint.
- **Persistence.** `committed_branch_stack` is serialised into the side file
  (`ctam/src/state/store.rs:33`). 18× the entries is 18× the checkpoint write on every commit
  unless persistence becomes incremental. ~~**Measure before raising the default.**~~ Measured
  (§4.2.3): **3 ms → 10 ms per commit**, linear in depth. Not a blocker; incremental journal
  persistence stays a follow-up.

#### 4.2.1 Sizing estimate for the retained journal

Derived from the data structures, **not measured** — offered to aim the measurement task above,
not to replace it. Superseded by the measurement in §4.2.3, which confirms the entry *count*
model below and refutes the ~70 B/entry byte cost by 6.4×. At `ctx_size = 27` and
`nMinorWorkRounds = 16`:

| step | value |
|---|---|
| padded header (119 + 9) | 128 B → 2 SHA-256 blocks |
| CXOR injections per block hash | 2 × 16 = 32 |
| bits through CXOR | 32 × 32 B × 8 = 8,192 |
| mutations (`out_bit == 1`, assuming ~uniform output) | ~4,096 |
| distinct overlay addresses | ~4,096 — collisions ≈ 4096²/(2·2²⁷) ≈ 0.06, negligible |

Cost per entry is dominated by the overlay key being a **one-element `Vec<usize>`**
(`ctam/src/state/branch.rs`, `let key = vec![idx]`): 24 B of `Vec` header in the bucket, 8 B for
the `bool` plus alignment, 1 B hashbrown control, ×1.14 for load factor, plus a *separate heap
allocation* of ~32 B for the single-element buffer — **≈ 70 B/entry, of which ~4 B carry
information** (a 27-bit index and one bit).

| | entries | memory |
|---|---|---|
| per block | ~4,096 | ~280 KiB |
| journal at depth 16 | ~65k | ~4.5 MiB |
| journal at depth 288 | ~1.18M | **~80 MiB** |
| trunk itself (2²⁷ bits) | — | 16 MiB |

**A 288-entry journal would be roughly 5× the trunk it overlays**, and that is a property of the
keying, not of 288. Three fixes, increasing in effort:

1. **Key by `u32` rather than `Vec<usize>`** — ~9 B/entry, **~10 MB** at depth 288. A type change,
   ~8× reduction, no algorithmic work.
2. **Freeze journal entries into a sorted `Vec<u32>`** with the value bit packed into the top bit.
   Rewind replays LIFO and needs no random access; only the *live* branch does. ~4 B/entry,
   **~4.7 MB**.
3. **Delta-encode the sorted indices** — mean gap 2²⁷/4096 = 32,768, varint 2–3 B, **~3 MB**, and
   the side-file write shrinks by the same factor.

**Decision for this phase: do none of them yet.** ~80 MiB is a price worth paying right now to
keep the representation simple and the code convenient to work on. The overlay keying is not on
the correctness path, the cost is a fixed additive constant rather than something that grows with
the chain or the trunk (see below), and none of the three fixes interacts with consensus — they
can land at any later point without touching a rule, a wire format, or a stored artifact. Fixes
(1)–(3) are recorded here so the option is costed and ready, not because they are scheduled.

Revisit when any of these becomes true: the ~80 MiB shows up as a real deployment constraint, the
side-file write time at 288 entries (§4.2, third bullet) turns out to dominate commits, or the
depth is raised again beyond 288.

**The journal cost does not scale with the trunk.** Entry count is set by the mutation count —
`8,192 input bits × ~50%` — which follows from the header length and `nMinorWorkRounds`, not from
`ctx_size`. A larger context changes only the collision term, and in the helpful direction. So
the "5× the trunk" ratio above is an artifact of sitting at the floor, not a property of the
design:

| | ctx 27 | ctx 33 (1 GiB trunk) |
|---|---|---|
| trunk | 16 MiB | 1,024 MiB |
| entries per block | ~4,096 | ~4,096 |
| collisions per block | ~0.06 | ~0.001 |
| journal at 288, current keying | ~80 MiB | ~80 MiB |
| **journal ÷ trunk** | **500%** | **8%** |
| journal with fix (1) | ~10 MB | ~23 MB (`u64` keys) |
| journal with fix (2) | ~4.7 MB | ~9.4 MB |

The journal is an additive near-constant; the trunk is exponential in the dial. As soon as the
memory dial rises — which is what GIP-0003 exists to allow — the journal stops being a
significant share of anything.

Two consequences of that, both load-bearing:

- **Fix (1) must be phrased as "the narrowest integer that holds `ctx_size` bits", not `u32`.**
  27-bit indices fit `u32`; 33-bit indices do not. Hardcoding `u32` would silently cap the memory
  dial at 32 — a consensus parameter constrained by an internal storage choice, which is exactly
  the kind of coupling to avoid. The daemon's ceiling is 63.
- **The shrink lag in §4.2.2 scales with the trunk even though the journal does not.** Pinning is
  a *factor* of the live size, so a `−1` step held for 288 blocks wastes ~16 MiB at the floor and
  **~1 GiB at ctx 33**. That is what turns `max_backing_drift_bits = 0` from tidiness into a
  requirement.

Assumptions to confirm when measuring: the ~50% mutation rate (uniformity of CXOR output bits),
the ~70 B/entry allocator behaviour (jemalloc size classes differ from glibc's), and that the PoW
stays single-pass rather than SHA256d, which would add ~50%.

#### 4.2.2 A deeper journal makes *shrinking* slower, and that needs a config change

This is the one place where a longer window actively hurts, and it is not obvious from the
constant's name.

```rust
// ctam/src/state/machine.rs:676 — evict_journal_beyond_backing_drift
let max_retained = self.context_size.saturating_add(self.max_backing_drift_bits);
// entries whose context_size exceeds max_retained are dropped, with all older ones

// ctam/src/state/machine.rs:648 — required_backing_context_size
// = max(live context_size, every journal entry's size, pending resizes, live branches)
```

**`max_backing_drift_bits` is a shrink-tolerance knob, not a general spread guard.** Growth never
produces drift: if live moves 27 → 28 while entries are still 27, `required_backing` is
`max(28, 27) = 28`, which is live, and nothing is pinned. Drift arises only when a journal entry
is *larger* than live — which happens only after a shrink.

So with `max_backing_drift_bits = 2`, a `−1` step drops the logical size immediately but keeps
`required_backing` at the old exponent until every entry recorded at that size drains out of the
journal. At depth 16 that is ≤ 16 blocks (~2.7 h). **At depth 288 it is ≤ 288 blocks (~2 days).**
The excess is bounded at 2× by the one-adjustment-per-window argument above, but the duration
scales with the window and the *absolute* waste scales with the live context (§4.2.1): 2× of
16 MiB at the floor is a nuisance, 2× of a 1 GiB context is not.

That lands exactly where the shrink was supposed to help. The memory dial steps down to re-admit
miners who could not hold the larger context; if their daemon still pins the larger backing for
two days, the dial has moved and the effect has not.

**Recommendation: set `max_backing_drift_bits = 0` alongside the depth change.** In steady state
every entry equals live, so the knob is inert and evicts nothing. At a shrink it fires once,
drops the oversized entries and their predecessors, and `reclaim_backing` truncates the allocation
immediately. The cost is that the rewind runway resets at the shrink boundary and rebuilds over
the following 288 blocks; a shrink can occur at most once per 1008-block period, so the
degradation is bounded and self-healing.

This raises the stakes on §4.6: a reorg arriving just after a shrink would have no journal to
rewind through and would take the reset path, which is `O(chain length)` until a bounded fallback
exists. The two should be decided together (§9, Q1 and Q3).

**Not taken with the depth change.** `max_backing_drift_bits` stays at 2. Setting it to 0 trades
the shrink lag for a runway that resets at every shrink boundary, and §4.6 — the bounded fallback
that would make that reset cheap — does not exist yet. Revisit when Q3 lands, or when the memory
dial first steps down on a live network.

#### 4.2.3 Measured, 2026-08-01

Measured with `ctam/scripts/bench_rewind_journal.py` against a release build of CTAM 0.5.1
(`3e4e70f`) on macOS/arm64 with the system allocator, at `ctx_size = 27` and
`nMinorWorkRounds = 16`: 340 blocks, each one `POST /crypto/cta_sha256` of a 119-byte header into
a kept branch followed by a checkpointed `POST /branches/{key}/commit`. Two runs, differing only
in the configured depth, so the journal separates cleanly from the 36.2 MiB baseline daemon.

| | depth 16 | depth 288 |
|---|---|---|
| daemon RSS above baseline | +24.2 MiB | **+511.5 MiB** |
| per journal entry | ~1.51 MiB | ~1.78 MiB |
| `committed_branches.bin` | 0.39 MiB | 6.87 MiB (24.4 KiB/entry) |
| commit latency, steady state | 2.9 ms | **9.7 ms** |
| `cta_sha256` latency | 1.0 ms | 1.0 ms |

**The entry-count model in §4.2.1 is confirmed; its byte cost is wrong by 6.4×.**
`GET /branches/{key}` reports 4,035 / 4,083 / 4,066 overlay entries for three successive blocks
against the ~4,096 predicted, so the ~50% CXOR mutation-rate assumption and the negligible
collision term both hold. What does not hold is ~70 B per overlay entry: the measured cost is
**~460 B**, i.e. ~1.78 MiB per block retained. On disk the same entry costs ~6.2 B, close to the
~4 B that actually carries information — so the gap is representation and allocator behaviour,
exactly the assumption §4.2.1 flagged as unconfirmed, and not something a different journal depth
can influence.

Consequences:

- **288 costs ~0.5 GiB of RSS at the floor context, not ~80 MiB.** The shape of the argument is
  unchanged — additive, flat in chain length, flat in `ctx_size` — but the constant is 32× the
  16 MiB trunk rather than 5×, and would still be ~50% of a 1 GiB trunk at ctx 33 rather than 8%.
  The §4.2.1 revisit trigger ("the ~80 MiB shows up as a real deployment constraint") is therefore
  much closer than the estimate suggested. **Fixes (1) and (2) are now recommended before any
  mainnet deployment**, though neither is required for correctness and neither is taken here.
  The disk figure predicts them well: a frozen sorted `Vec` at ~4 B/entry lands near the ~4.7 MB
  §4.2.1 projects.
- **The side-file write is not a blocker, and Q1's blocking concern is closed.** The rewrite is
  full, not incremental, so its cost is linear in depth — 2.9 ms at 16, 9.7 ms at 288 — but 10 ms
  against a 600-second block interval is a 0.002% duty cycle. Incremental journal persistence
  stays a follow-up rather than a prerequisite. Where it does show up is a long replay: 288
  commits at ~10 ms is ~3 s of side-file writes on top of hashing, which is the cost Q2 (§4.4)
  weighs when deciding how much of the tail stays block-granular.
- **Hashing is unaffected**, as expected: 1.0 ms per block at both depths. The journal is written
  and read, never searched, on the commit path.

### 4.3 Regtest is the pathological case

This repo's regtest uses a 4-block retarget period and an 8-block week
(`src/kernel/chainparams.cpp:571-574`, [ChangeLog.md](ChangeLog.md) §1.5), so a 288-entry window
still spans 36 weeks and the context size can swing on nearly every block. The §4.2 argument that
`drift ≤ 1` is a *mainnet* argument and does not carry to regtest: `max_backing_drift_bits` will
be hit there and `rewind_usable_depth` will sit below 288. **Regtest keeps a small configured
depth** (16, or whatever the test needs); the 288 default is for mainnet/testnet/signet only, and
the functional suite must assert against `rewind_usable_depth`, never against the configured
number.

Implemented as `REGTEST_REWIND_HISTORY_DEPTH = 16` in `test/ctam/ctam_server_bootstrap.py`, passed
to every daemon the suite spawns via the new `ctam --rewind-history-depth` flag. The flag beats
the config file so a harness can pin a window without editing `ctam/config.toml`; §4.2.3 also
makes it the difference between a 60 MiB and a 550 MiB daemon per node, which matters when the
framework runs one per node.

### 4.4 Replay segmentation needs a matching decision

`ReplayAndCommitRun` commits in context-homogeneous segments of at most
`MAX_REPLAY_SEGMENT_BLOCKS = 16`, keeping the last 16 blocks as one commit each so near-tip
rewinds retain block granularity (`src/crypto/ctam_client.h:256,305`). One constant is doing two
jobs there: *how much replay to batch into a commit* and *how far back the journal stays
block-granular*. A 288-entry window whose last 272 entries are coarse 16-block segments is not
really a 288-block window — rewinding to a fork point older than 16 blocks lands inside a segment
and costs a replay from that segment's base.

Recommendation: split them. Keep `MAX_REPLAY_SEGMENT_BLOCKS = 16` for the bulk prefix of a long
replay, and make the granular tail equal the configured rewind depth, so every entry the journal
retains is one block. At 288 those are now the same concept — "the window" and "the part that is
exact" — and there is no reason for them to differ. This raises the journal entry count during a
long replay, which is exactly the §4.2 retention measurement, so the two decisions settle
together (§9, Q2).

### 4.5 How the header field relates

Journal entries are height-keyed. With 16 entries, locating the entry for a fork point is trivial
either way. With 288, "which journal entry corresponds to this header" is a real lookup — and a
header that carries its own height answers it by subtraction instead of by an index walk. The
window enlargement is what makes M2 pay.

### 4.6 The fallback beyond the window should also be bounded

Sizing the window is only half the problem, and arguably the less important half. Beyond it,
`EnsureCtamAlignedTo` resets and replays **from genesis** (`src/node/ctam_sync.cpp:125`) —
`O(chain length)`. Core's equivalent for a pruned node past `MIN_BLOCKS_TO_KEEP` is to re-fetch
the missing span from peers, which is `O(reorg depth)` and merely needs the network. Our fallback
is worse-shaped than the one Core is content to live with, even though ours needs no network at
all.

CTAM persists one live state, not a history of snapshots (`AdminSaveState` / `AdminLoadState`,
`ctam/src/state/store.rs`). If it also retained a coarse full-state snapshot — say one every 288
blocks — then reset-and-replay becomes "load the nearest snapshot, replay at most 288 blocks",
and the depth of the fine-grained journal stops being the thing that protects us from a
pathological path. That is the direct analogue of Core not replaying from genesis because it
keeps a UTXO set.

This is a recommendation, not part of the proposed change; it is recorded here because it is the
reason 288 is sufficient rather than a compromise. See §9, Q3.

---

## 5. Consensus and validation rules

### 5.1 New consensus rule

In `ContextualCheckBlockHeader` (`src/validation.cpp:4237`), alongside the existing
`bad-diffbits` and `bad-ctam-major` equality checks and using the same "trusted value, then
equality" shape:

```c++
if (block.nHeight != static_cast<uint32_t>(nHeight)) {
    return state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER,
                         "bad-height", "incorrect block height in header");
}
```

`nHeight` is already computed at `src/validation.cpp:4241` as `pindexPrev->nHeight + 1`, and is
non-negative for every index entry, so the cast is total.

Placement: before the CTAM verification block (`src/validation.cpp:4268`). The reason is
determinism, not cost — this check needs nothing but the parent index and always gives the same
answer, so it belongs with the other pure equality checks that already sit there. **No claim is
made that the CTAM round-trip is expensive.** Verification runs on a branch, and creating a
branch and rewinding it to a lower height is a cheap operation
([ChangeLog.md](ChangeLog.md) §2.4, [reorg-n-ctam-orchestration.md](reorg-n-ctam-orchestration.md));
nothing in this document is designed around avoiding round-trips, and per
[CLAUDE.md](../../../../../CLAUDE.md) no such cost may be asserted here without a benchmark.

**`CheckBlockHeader` does not check this field.** Like the rest of BNG's work checks, it is
state-sensitive — there is no parent, so there is nothing to compare against
([ChangeLog.md](ChangeLog.md) §2.5).

Genesis: the field is part of the header, so every network's genesis block must be re-mined with
`nHeight = 0` (§6).

### 5.2 Header batch prefiltering

Two distinct uses, with different safety arguments.

**(a) Intra-batch consecutiveness — a hard local check.** `CheckHeadersAreContinuous`
(`src/net_processing.cpp:2545`) already requires `headers[i].hashPrevBlock == headers[i-1].GetHash()`.
Add the matching height requirement:

```text
headers[i].nHeight == headers[i-1].nHeight + 1
```

evaluated in 64-bit so a first header claiming `UINT32_MAX` cannot wrap the successor comparison.

A batch violating this is internally inconsistent regardless of what it connects to — the claim
contradicts itself. `Misbehaving()` on it is sound, and it is the same class of judgement the
existing continuity check already makes.

**(b) Widening the work-requirement prefilter.**
`GetBranchPeriodWorkRequirementsForHeaderBatch` gains a second entry point that takes the batch's
*claimed* first height instead of a first parent. The safety rule is unchanged from
[only-partial-anti-DoS.md](only-partial-anti-DoS.md) and must be stated in the code:

> The claimed height selects **which of our own trusted tuples** to test the batch against. It is
> never a source of a tuple. If the claim is a lie, the batch is measured against the wrong tuple
> and fails the prefilter — which is a *rejection of a batch we could not have accepted anyway*,
> because the same header will meet the real tuple in `ContextualCheckBlockHeader` or not at all.

Therefore:

- A prefilter **failure** on a claimed-height-selected tuple must **not** call `Misbehaving()`.
  It is a *cannot tell* (compare `BRANCH_STATE_MISMATCH`, [ChangeLog.md](ChangeLog.md) §2.4):
  banning on it would let an attacker get honest peers banned by feeding them headers with
  mis-stated heights.
- A prefilter **pass** proves nothing new. Contextual validation still runs the full check,
  including the CTA-SHA256 replay.
- The existing parent-known path (`src/pow.cpp:256`) keeps its current behaviour and its
  `Misbehaving()` rights; it does not consult the header field except through §5.1.
- The `fPowAllowMinDifficultyBlocks` exclusion stays. Height does not make per-block energy
  difficulty predictable.
- All period arithmetic on a claimed height is done in `int64_t`, as the existing path already
  does (`src/pow.cpp:270-271`), because the claim is attacker-chosen across the full `uint32_t`
  range.

**Do not let this widen into a claim that heights make the branch-period tuple globally
determined by height.** It is not, and §6.1 of [unified-pow-check.md](unified-pow-check.md)
explains why: two forks in the same numbered period can hold different tuples if they crossed the
boundary through different blocks. The header field tells us the claimed *period index*; it tells
us nothing about *which boundary block* the branch crossed.

### 5.3 BIP34 cross-check

Where BIP34 is enforced (`src/validation.cpp:4356`), additionally require

```text
coinbase_height == block.nHeight
```

This is redundant with §5.1 for any block that reaches `ContextualCheckBlock`, and reads only
data already parsed. Reuse `bad-cb-height` rather than minting a reject reason for a state that
§5.1 already excludes.

### 5.4 What must never trust the claimed height

The value is unambiguous but unverified until §5.1 runs. Out of bounds for `header.nHeight` on
any header that is not yet connected:

- any `state.Invalid(...)` decision;
- chainwork accounting and chain selection;
- CTAM commit or rewind preconditions on the trunk (those take the *connected* height);
- BIP9/versionbits, checkpoint, and assumeutxo comparisons;
- **the size of any allocation, reservation, or loop bound.** A peer may claim `UINT32_MAX`. No
  code path may turn a claimed height, or a difference of two claimed heights, into a count of
  things to allocate.

In-bounds: prefilter tuple selection (§5.2b), presync progress logging, DoS bookkeeping, and
debug output.

---

## 6. Compatibility

This is a hard fork of the header format: old and new headers are not mutually parseable, and
every existing block hash changes.

BNG has no live network, so the plan is a clean break rather than an activation height:

- Every network's genesis is re-mined; `chainparams.cpp` hashes updated.
- Regtest assumeutxo height-110 `blockhash` updated again (the UTXO set stays content-identical,
  as in [ChangeLog.md](ChangeLog.md) §1.5, so `hash_serialized` and `m_chain_tx_count` do not
  move).
- All existing CTAM-mined test chains and cached functional-test datadirs are invalidated. So are
  any persisted CTAM state directories, since the committed block hashes change.
- The `BNG_HEADER_V1_*` constants are replaced, not kept alongside. There is no v1 chain to read.

No `nVersion` bit, no deployment, no dual-parse path. If a testnet is running when this lands, it
is reset.

---

## 7. Implementation plan

Phases are ordered so the tree builds and the suite passes at the end of each one.

### Phase 0 — measure the rewind window — **done**

The §4.2 measurements (retained overlay bytes and side-file write time at 288 entries, and whether
CTAM's in-memory `CommittedBranchState` retention needs reworking at that depth) gate Phase 5, not
Phase 1. The header change can land first and independently.

Results in §4.2.3, reproducible with `ctam/scripts/bench_rewind_journal.py`. The gate is passed:
the side-file write stays at ~10 ms per commit. The retention answer is "it works, and it should
be reworked" — ~0.5 GiB rather than the estimated ~80 MiB — which is a recommendation carried
forward, not a blocker on Phase 5.

### Phase 1 — the header primitive

- `src/primitives/block.h` — add `uint32_t nHeight` after `nMinorWorkRounds`; add it to
  `SERIALIZE_METHODS` in that position, to `SetNull()`, and to `CBlock::GetBlockHeader()`.
  Replace `BNG_HEADER_V1_SIZE`/`BNG_HEADER_V1_NONCE_OFFSET` with the v2 constants (119/115).
- `src/primitives/block.cpp` — `CBlock::ToString()`.
- Size assertions: `src/validation.cpp:3970`, `src/node/blockstorage.cpp:1026`,
  `src/crypto/ctam_mining.cpp:32,36`, `src/rpc/mining.cpp:1074`.
- `src/test/bng/header_tests.cpp` — the serialisation vector, the size assertion, and the nonce
  offset bytes (`:48-59`) all move.

### Phase 2 — consensus rule

- `src/validation.cpp` — the `bad-height` check (§5.1) and the BIP34 cross-check (§5.3).
- Confirm `CBlockIndex` needs no new member (it already has `nHeight`) and no `CDiskBlockIndex`
  change beyond the header field itself.

### Phase 3 — block production

- `src/node/miner.cpp` — `pblock->nHeight = static_cast<uint32_t>(nHeight)` in `CreateNewBlock`,
  beside the existing `nMajorWorkCtxSize` assignment.
- `src/rpc/mining.cpp` — `getblocktemplate` already emits `height`; make sure the CTAM job path
  and `generateblock` set the field, and that `header_size`/`nonce_offset` report v2.
- `src/bitcoin-util.cpp` — `grind` builds a header payload; update its offsets.

### Phase 4 — P2P

- `src/net_processing.cpp:2545` — the consecutiveness check (§5.2a), in 64-bit.
- `src/net_processing.cpp:2872` / `src/pow.cpp:256` — the claimed-height overload (§5.2b), with
  the no-`Misbehaving()` rule enforced at the call site in `CheckHeadersPoW`
  (`src/net_processing.cpp:2486`), and the §5.4 fence written into the function's comment rather
  than only here.
- `src/headerssync.cpp` — verify the REDOWNLOAD batch swap ([ChangeLog.md](ChangeLog.md) §3
  item 4) still re-derives everything it needs. No decode reference is required any more.

No new helper header: with a full-width field the only helper worth extracting is the batch
consecutiveness predicate, which belongs next to `CheckHeadersAreContinuous`.

### Phase 5 — CTAM — **done except the §4.4 segmentation split**

- ~~`ctam/config.toml`, `DEFAULT_REWIND_HISTORY_DEPTH` in `ctam/src/state/machine.rs` — 16 → 288~~
  **done**, with Core's `MIN_BLOCKS_TO_KEEP` and the two-day derivation named in both comments so
  the provenance of the number survives.
- ~~`ctam/doc/` — `REWIND_BRANCH.md`, `api/05-branch-operations.md`, `api/01-overview.md` all
  quote "default 16"~~ **done**; `api/01-overview.md` also documents the new
  `--rewind-history-depth` flag and its precedence over the config-file key.
- ~~Persistence: if the §4.2 measurement says the side-file write is now the bottleneck,
  incremental journal persistence is a prerequisite~~ — measured at ~10 ms per commit (§4.2.3),
  so it stays a follow-up.
- `src/crypto/ctam_client.h:256` — the segmentation split from §4.4. **Not done**: still Q2, and
  §4.2.3 gives it the write-cost half of its answer (~10 ms per retained commit during replay).
  `MAX_REPLAY_SEGMENT_BLOCKS` remains 16.
- `src/node/ctam_sync.cpp` — verify the reset-and-replay fallback (`:125`) and the runway test
  (`:349`) behave at the new depth; form commit/rewind preconditions from the header height where
  that removes an index lookup (M2). Both call sites read `rewind_usable_depth` and neither
  encodes a depth constant, so the raise needs nothing from them; the M2 lookup work is separate.
- ~~Regtest CTAM bootstrap (`test/ctam/ctam_server_bootstrap.py`) pins the small depth per §4.3~~
  **done** — `REGTEST_REWIND_HISTORY_DEPTH = 16`, passed on the daemon command line.

### Phase 6 — RPC

- `getblockheader` / `getblock` — the existing `height` field is now also a header field; document
  it in `RPCResult` next to the `major_work_ctx_size` and `minor_work_rounds` entries added in
  [ChangeLog.md](ChangeLog.md) §7, and confirm the emitted value comes from the index rather than
  the header so it stays authoritative for blocks reached by any path.

### Phase 7 — Python test framework

- `test/functional/test_framework/messages.py` — `CBlockHeader.__slots__` (`:712`), `__init__`
  (`:736`), `deserialize` (`:747`), `serialize` (`:762`), `__repr__` (`:778`, `:863`), and the
  `CBlock` copy path (`:725`).
- `test/functional/test_framework/blocktools.py:111` — set the field from the template `height`.
- `test/functional/test_framework/ctam_block_solver.py` — header dicts at `:144,302,340,363` and
  any hard-coded payload length or nonce offset.

### Phase 8 — chain reset

Re-mine genesis per network, update `chainparams.cpp`, the regtest assumeutxo `blockhash`, every
hard-coded block hash in the unit and functional suites, and drop cached chain data. Expect a
broad but mechanical diff.

---

## 8. Test plan

**Unit (`src/test/`)**

- `bng/header_tests.cpp` — v2 serialisation vector; `GetSerializeSize == 119`; nonce at 115;
  round-trip.
- `validation_tests` / a new case — `bad-height` for off-by-one, for a value equal to the
  parent's, for zero on a non-genesis block, and for `UINT32_MAX`; acceptance at the exact value.
- `pow_tests.cpp` — the claimed-height prefilter overload: selects the right tuple for an
  in-period claim, returns *cannot prefilter* for a boundary-crossing claim, and never returns a
  tuple derived from the claim itself.
- The §5.4 allocation fence — a batch whose first header claims `UINT32_MAX` and whose second
  claims `0`, asserting the consecutiveness check rejects it without any intermediate 32-bit
  wrap, and that nothing is sized from the claim.

**Functional (`test/functional/`)**

- `feature_dual_pow.py` — extend phase D with a header carrying a wrong `height` and assert
  `bad-height`.
- A p2p test that sends a batch with non-consecutive heights and asserts the peer is punished
  (§5.2a), plus one that sends a batch with *uniformly shifted* but internally consistent heights
  connecting to nothing, and asserts the peer is **not** punished (§5.2b).
- `feature_dual_pow.py` phase F — assert the deep reorg now takes the rewind path rather than
  reset-and-replay, reading `rewind_usable_depth` from `/status` (§4.3: never the configured
  depth).

**CTAM (`ctam/tests/`)**

- Journal retention at the raised depth: eviction order, `rewind_usable_depth` collapsing under
  `max_backing_drift_bits` after two `+1` transitions, and side-file save/load round-trip timing
  at 288 entries (the §4.2 measurement, kept as a regression benchmark).

---

## 9. Open questions

**Q1 — is 288 affordable?** **Yes, decided: ship it at the current representation.** §4.2.1
estimates ~80 MiB at depth 288, which is a fixed additive constant — it does not grow with the
chain, and it does not grow with the trunk. That is an acceptable price at this phase in exchange
for leaving the data structure simple. The compaction options (~10 MB / ~4.7 MB / ~3 MB) are
costed in §4.2.1 and deferred; none touches consensus, so they can land whenever the cost starts
to matter.

~~Still genuinely open, and cheaper to answer than to argue about: the mutation rate assumption,
the real allocator cost per entry, and **side-file write time at 288 entries**.~~ **All three
measured, §4.2.3.** The mutation rate holds (4,035–4,083 overlay entries per block against ~4,096
predicted). The write time does not block: ~10 ms per commit, so incremental journal persistence
is a follow-up. The allocator cost is the surprise — ~460 B per overlay entry rather than ~70 B,
putting the journal at ~0.5 GiB rather than ~80 MiB. 288 shipped anyway, since the trade in Q1 was
about representation complexity and that trade is unchanged; but the compaction fixes moved from
"whenever the cost starts to matter" to "recommended before mainnet".

**Q2 — granular replay tail.** §4.4 recommends making the granular tail equal the configured
depth (288) and keeping `MAX_REPLAY_SEGMENT_BLOCKS = 16` only for the bulk prefix. Raises entry
counts during long replays, so it settles together with Q1. **Still open**; Q1's measurement gives
it the per-commit price (~10 ms of side-file write, ~1.78 MiB retained) but not the decision.

**Q3 — bounded reset fallback.** §4.6: a coarse periodic full-state snapshot would make
reset-and-replay `O(distance to snapshot)` instead of `O(chain length)`. Not part of this change;
recorded because it is what makes 288 sufficient rather than a compromise.

**Q4 — does `nHeight` belong in the MMR leaf?** GIP-0009 territory. Noted, not decided here.

*Resolved:* field width — 32 bits, §2.3. Height-epoch encoding, nearest-wrap decode and the
fresh-IBD decode reference are all moot and have been removed from this document. Rewind window
depth — 288, §4.1; 2048 was considered and rejected.

---

## 10. Not in scope

- No activation logic, version bit, or dual-parse compatibility path (§6).
- No change to chainwork. Height contributes nothing to chain selection, for the same reason
  `nMajorWorkCtxSize` does not ([energy-vs-mem.md](energy-vs-mem.md)).
- No change to the branch-period constancy argument. The header field narrows *which* trusted
  tuple to test against; it does not make the tuple derivable from height
  ([unified-pow-check.md](unified-pow-check.md) §6.1).
- No consensus maximum for height. `uint32_t` exceeds any reachable height by ~81,700 years; the
  attacker-chosen range is handled by §5.4, not by a bound.
