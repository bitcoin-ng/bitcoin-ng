# GIP-0010: Cheap Work Discovery for Header Sync

**Status**: drafted
**Created**: 2026-08-03
**Source**: the hanging note at the end of
[`GIP-0003 spec/07-p2p-headers.md`](../archived/GIP-0003-dual-mining-difficulty/spec/07-p2p-headers.md), and
the gap recorded in [`GIP-0003 analysis/presync.md`](../archived/GIP-0003-dual-mining-difficulty/analysis/presync.md).

## Companion notes

- [`presync.md`](presync.md) — what `headerssync` actually did, which of its assumptions BNG breaks,
  and the staged pipeline that replaces it. **Analysis.**
- [`delta-snapshots-on-disk.md`](delta-snapshots-on-disk.md) — the CTAM-side contract: contiguous
  on-disk XOR deltas every 144 blocks, and the navigation primitives they enable. **Architecture.**

Shared build and test workflow guidance lives in
[`doc/development/README.md`](../../development/README.md).

## Abstract

GIP-0003 deleted `headerssync` as a mechanical consequence of making a block's identity its
proof-of-work digest. The deletion was correct — `headerssync`'s premise was that a header's work can
be checked from the header's own bytes, and that premise does not survive CTA-SHA256. But nothing
replaced the *capability* it provided: learning how much work a peer's chain carries **before**
committing resources to it. GIP-0010 specifies what a BNG replacement must do, what it may never do,
and the two mechanisms it rests on — a staged header pipeline in which every punishable check is
derived from a trusted anchor rather than from a peer claim, and a CTAM contract for on-disk delta
snapshots that makes historical trunk states reachable without rewinding or resetting the trunk.

This GIP is `drafted` and its Open Questions are genuinely open. It exists to make the problem
precise enough to be worked on, not to claim it is solved.

## Motivation

Three facts, in the order they arrived, which together define the hole this GIP addresses.

**1. The capability was removed, deliberately, and nothing took its place.**
[GIP-0003 §3](../archived/GIP-0003-dual-mining-difficulty/README.md) records why: an unverified BNG header has
no name, so it cannot be stored, so `PRESYNC` cannot be cheap and `REDOWNLOAD` has nothing to
commit to. The anti-DoS memory bound became structural. What did *not* become structural is the
ability to answer "is this chain worth following?" without paying per-header verification for the
answer.

**2. The hole is no longer neutral.**
[`spec/05-chainwork.md`](../archived/GIP-0003-dual-mining-difficulty/spec/05-chainwork.md) made chain
selection price both dials: `attempts << (ctx − 27)`, with `BNG_MAJOR_WORK_CTX_SIZE_MAX = 63` giving
a maximum shift of 36 bits. Claimed-work accounting now reads an attacker-chosen `uint16_t` that
nothing on the cheap path validates. A fabricated `nMajorWorkCtxSize` inflates a header's claimed
contribution by up to 2³⁶. Before the chainwork change this cost the attacker nothing and gained
them nothing; now it gains them a great deal.

**3. Core's answer was easy for reasons BNG does not have.**

| | Property Core relies on | BNG |
|---|---|---|
| **P1** | A header's PoW is checkable from its own bytes, with zero chain context | **false** — CTA-SHA256 needs the parent's CTAM state |
| **P2** | A header has a stable name computable by anyone, without verifying anything | **false** — the name *is* the digest |
| **P3** | Verification is stateless: height *N* without heights `1..N−1` | **false** — state is sequential replay |
| **P4** | Verification is negligible next to storage (one SHA256d) | **unmeasured**, and certainly not negligible |

Every design below is an attempt to buy back some of what P1–P4 gave away, using the only thing BNG
has that Core does not: a consensus schedule whose two dials are **rate-limited in both directions**,
and a CTAM state model built on sparse XOR overlays.

## Goals

- Specify a header pipeline in which every **punishable** verdict derives from a trusted anchor, and
  every claim-derived verdict is *cannot tell*.
- Bound what a peer may claim, using arithmetic alone, before any CTAM work is spent.
- Specify the CTAM contract that decouples verification from trunk position.
- Enumerate what remains unsolved, precisely enough that each item is a piece of work rather than a
  topic.

## Non-goals

- **Restoring "count work without proving it".** That economy died with P1 and cannot be recovered.
  Any BNG mechanism either proves work or bounds claims; it never accumulates unproven work as if it
  were real.
- **A two-pass download.** No `PRESYNC`/`REDOWNLOAD`, no commitment bitset. One pass.
- **Replacing contextual validation.** Everything here is a prefilter or a scheduling decision.
  `ContextualCheckBlockHeader` remains the only place a header is accepted.

## Specification

The pipeline is staged so that the cheapest stages run first and each stage is allowed to fail only
in one direction. Stage numbering is stable and referred to by both companion notes.

### 1. Stage 0 — the anchor

- A batch MUST connect to a `CBlockIndex` already in our index before any later stage runs. A batch
  that does not connect is handled as unconnecting and MUST NOT be punished.
- Every bound, height, and schedule value used in Stages 1 and 2 MUST be derived from that anchor.
  A value taken from a peer claim MAY be *tested*; it MUST NOT be a *source*.

The anchor — not the `nHeight` field — is what makes the rest of this possible. Within an anchored
batch, height is derivable as `anchor.nHeight + 1 + i`, so the claimed height becomes redundant, and
redundancy is what makes it checkable.

### 2. Stage 1 — free checks (zero CTAM, punishable)

Each rule here is derived from the anchor, so a failure is *provably* a lie and `Misbehaving()` is
sound. This is the stage GIP-0003's prefilter approximates today with a tip snapshot and a
compact-target fallback.

- Claimed heights MUST count up by one within the batch (already enforced; a self-contradiction is
  sound to punish whatever the batch connects to).
- Each header's claimed `nHeight` MUST equal its derived height. A mismatch inside an anchored batch
  is a provable lie, **not** a cannot-tell.
- Each header's `{nBits, nMajorWorkCtxSize, nMinorWorkRounds}` MUST equal the value the schedule
  produces at that derived height, replayed forward from the anchor using the batch's own claimed
  timestamps. This is strictly stronger than `PermittedDifficultyTransition`, which only ever
  compared adjacent pairs.
- The batch MUST satisfy the **minimum-blocks-to-reach-W** bound: the rate limits (`nBits` at most 4×
  per boundary; `nMajorWorkCtxSize` at most ±1 per MEMORY retarget, floor 27) give a computable
  lower bound on how many blocks any chain needs to reach a claimed cumulative work. A batch
  claiming more work in fewer blocks is lying about its schedule, and the bound was derived by us.
- All of Stage 1 MUST be skipped on `fPowAllowMinDifficultyBlocks` networks, where `nBits` moves per
  block and the envelope is meaningless.

Derivation of §2 and its limits: [`presync.md`](presync.md) §5.

### 3. Stage 1b — decline (no punishment, cacheable)

- If no continuation of the offered chain can overtake our tip within the peer's remaining header
  budget, the batch MUST be declined without punishment, and the verdict SHOULD be remembered.
- A decline is **permanent** for a fork with bounded headroom and a **budget** for a deep fork; the
  two cases MUST NOT be conflated. The budget is a bandwidth policy value, not a consensus one.

### 4. Stage 2 — overlay verification

- Verification MUST run on an overlay. It MUST NOT move, resize, or commit the trunk.
- A batch MUST be segmented at context-size transitions. Transitions occur only at retarget
  boundaries, so a 2000-header batch contains at most two. Segment boundaries are located from
  *claimed* timestamps and are therefore a guess; a wrong guess MUST fail closed.
- The batch verification call MUST abort at the first failure. This is a security parameter, not an
  implementation detail: it is what bounds a lying peer's cost to one digest per batch rather than
  one per header.
- Consensus MUST remain in BNG. CTAM returns verdicts and digests; BNG independently re-checks each
  digest against the target, the chaining (`headers[i+1].hashPrevBlock == digest[i]`), and the
  schedule.

### 5. Stage 3 — admission

- A header is named by its digest, and naming is what admits it to the block index. No separate
  memory bound is required, and no commitment scheme is needed to enforce one.

### 6. Standing invariants

These hold across all stages and are restated here because every layer that produces a verdict has
to repeat them.

- Claimed work MAY be used only to **decline** work. It MUST NOT accept anything and MUST NOT
  punish anyone.
- A verification that cannot reach the state it needs is **cannot tell**, never *invalid*. Calling
  `Misbehaving()` on a cannot-tell would let an attacker get honest peers banned — the rule from
  [`spec/06-header-validation.md`](../archived/GIP-0003-dual-mining-difficulty/spec/06-header-validation.md)
  and [`spec/07-p2p-headers.md`](../archived/GIP-0003-dual-mining-difficulty/spec/07-p2p-headers.md) applies
  unchanged.
- A prefilter **pass** proves nothing new.

## Backwards Compatibility

Nothing on the wire changes shape. `getheaders` and `headers` keep their current semantics and
limits. The delta-snapshot contract is CTAM-side and is not consensus; a node whose daemon does not
provide it falls back to the existing rewind-journal and reset paths, more slowly.

Two pieces of surface currently advertise the deleted mechanism and should be resolved by whatever
lands here: `presynced_headers` in `getpeerinfo` is permanently `-1`, and the Qt header-presync
progress label is unreachable because `headerTip` is now always called with `presync=false`.

## Security Considerations

- **The prefilter is not a work gate.** Stage 1 bounds what a peer may *claim*. It is not evidence
  that any work was done, and text describing it MUST NOT say otherwise.
- **Punishment asymmetry is the load-bearing rule.** Every new check added by this GIP must be
  classified as anchor-derived (punishable) or claim-derived (cannot tell) before it is written, not
  after.
- **The memory dial is the live inflation vector.** Until Stage 1 enforces the schedule, an
  unvalidated `nMajorWorkCtxSize` inflates claimed work by up to 2³⁶ in every consumer listed in
  [`spec/05-chainwork.md`](../archived/GIP-0003-dual-mining-difficulty/spec/05-chainwork.md) §5 — including
  `CalculateClaimedHeadersWork` and `GetAntiDoSWorkThreshold`. This is the single strongest argument
  for doing Stage 1 first.
- **Snapshots are a new trust surface.** A branch seeded from a corrupted or tampered delta produces
  wrong digests, hence wrong block ids, hence silent consensus divergence — the worst available
  failure mode. The self-test in [`delta-snapshots-on-disk.md`](delta-snapshots-on-disk.md) §7 is not
  optional.
- **The threat may have moved rather than disappeared.** Core's fresh-node DoS was memory; BNG's is
  CPU, since naming a header costs a digest. Whether that is bounded depends on how reliably a junk
  batch reaches a *provable* rejection instead of a cannot-tell.

## Deployment / Activation

No activation height and no consensus deployment: Stage 1 tightens a local policy filter, Stage 2
changes how BNG drives CTAM, and the snapshot contract is daemon-side. Ordering is by dependency,
not by network:

1. Stage 1 (schedule derivation and the envelope bound) — no CTAM change, no new API.
2. The delta-snapshot contract on the CTAM side, behind a capability check.
3. Stage 2 segmentation and batch verification, once snapshots make anchoring trunk-independent.
4. Retire the two dead presync surfaces named under Backwards Compatibility.

## Reference Implementation

- [`src/net_processing.cpp`](../../../src/net_processing.cpp) — `CheckHeadersPoW`,
  `CheckHeadersAreContinuous`, `TryLowWorkHeadersSync`, `ProcessHeadersMessage`.
- [`src/pow.cpp`](../../../src/pow.cpp) — schedule replay, `GetDualPowAdjustment`, the two
  retarget rules the envelope is derived from.
- [`src/node/ctam_miner.cpp`](../../../src/node/ctam_miner.cpp) — `VerifyHeaderOnce`,
  `replay_known_lineage`, the verification-branch registry, and the context-size constraint at the
  heart of segmentation.
- [`src/crypto/ctam_client.h`](../../../src/crypto/ctam_client.h) — where a snapshot navigation
  API would live.

## Test Plan

Deferred until the Open Questions below are resolved; a test plan for an unsettled design is a
liability. Two constraints are already known and should shape it:

- Regtest is the **pathological** case for segmentation, not the easy one. Its retarget interval is
  four blocks, so a full-size batch crosses hundreds of context transitions where mainnet crosses at
  most two. Any segmentation logic must be exercised there.
- Stage 1 is skipped entirely on `fPowAllowMinDifficultyBlocks`, which is most test networks. A
  functional suite that only runs on regtest will cover none of it, so coverage needs a
  min-difficulty-disabled network or a unit-level harness.

## Open Questions

Nothing here is settled. Each item is phrased so that an answer is a decision, not an opinion.

**On CTAM capability** — these gate everything else:

1. Is a CTAM context delta self-contained and loadable — can it be written to disk, read back, and
   XOR-composed by a process other than the one that produced it? If a context can only exist inside
   a running daemon's address space, the snapshot contract is a much larger ask than it appears.
2. Can a branch be created at, or resized to, a context size other than the trunk's? Snapshots answer
   this for *anchoring*; it remains open for the at-most-two mid-batch transitions.
3. Is a header's read set data-dependent on context contents, or derivable from the header alone? If
   the latter, conflict checking is free and intra-chain parallel replay is straightforward; if the
   former, it is speculate-and-retry.

**On the pipeline:**

4. What is the per-peer header budget that Stage 1b's deep-fork case reduces to? Nothing in
   consensus suggests a value.
5. Does the batch prefilter still earn its complexity now that the parent is always present? This is
   GIP-0003 **P-07**, and per that entry the answer should be a measurement of how often it fires.
6. Should the deep-fork ceiling be made explicit? Today a batch that cannot clear
   `GetAntiDoSWorkThreshold` is dropped and `ProcessHeadersMessage` returns *before* re-requesting,
   so the sync stalls with no retry rather than degrading.

**On cost — measurement tasks, and per
[`CLAUDE.md`](../../../CLAUDE.md) they MUST NOT be answered by assertion:**

7. What does honest IBD cost, in wall-clock, at mainnet context sizes? This is the number the whole
   design rides on, and snapshots explicitly do not improve it.
8. What is a single block's overlay delta size relative to the full context at a given
   `nMajorWorkCtxSize`? That ratio decides whether speculative parallel replay is viable, and the
   rewind journal's retained-overlay figure is the obvious place to start.
9. Does a batch verification call actually beat *N* individual `VerifyHeaderOnce` calls? If not, the
   batch API is unnecessary and only the context-size question matters.

## Relationship to other GIPs

- **GIP-0003** created this gap and describes it from the consensus side. Its
  [`spec/07-p2p-headers.md`](../archived/GIP-0003-dual-mining-difficulty/spec/07-p2p-headers.md) is where
  this GIP picks up, and its [`analysis/presync.md`](../archived/GIP-0003-dual-mining-difficulty/analysis/presync.md)
  is the predecessor of [`presync.md`](presync.md) here. That analysis was written while
  `HeadersSyncState` still existed and describes it as live code; where the two disagree, **this GIP
  is right**.
- **GIP-0004** supplies the CTAM REST interface the snapshot contract extends.

## Changelog

- 2026-08-03: drafted
