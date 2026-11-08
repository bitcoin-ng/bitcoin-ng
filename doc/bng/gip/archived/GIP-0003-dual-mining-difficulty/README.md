# BNG-0003: Dual Mining Difficulty

**Status**: accepted
**Created**: 2026-03-23
**Rewritten**: 2026-08-03 — the original text specified a two-lane `nMemBits` model with
SHA256d/CTAM algorithm switching that was never implemented. It is preserved at
[`archive/2026-03-23-two-lane-nMemBits.md`](archive/2026-03-23-two-lane-nMemBits.md) for
provenance. Nothing in it is normative.

---

## Abstract

Every BNG block is proved by one proof-of-work — CTA-SHA256 (`csha256`), executed by the CTAM
daemon against the parent block's retained context state. There is no algorithm switching. What
GIP-0003 changes is that the *cost* of that proof has **two independent dimensions**, both
committed in every header and both scheduled by consensus:

| | Energy | Memory |
|---|---|---|
| Header field | `nBits` | `nMajorWorkCtxSize` |
| Prices | how many attempts a block takes | how expensive each attempt is (`2^m` bytes of retained context) |
| Retargets | on odd weeks | on even weeks |

Exactly one dial retargets per retarget-period boundary, chosen by the parity of the week the
**parent's median time past** falls in. The other is copied from the parent unchanged.

## Motivation

A single hardware-optimisation axis tends toward monoculture. Pricing mining in two currencies at
once — joules *and* bytes — means no single optimisation path wins forever, and the chain gets two
independent levers instead of one. Alternating the two dials removes the ambiguity that would
otherwise make a fast week uninterpretable: was hashing too cheap, or memory too small?

The full argument is [`spec/00-two-dials.md`](spec/00-two-dials.md).

---

## Why this GIP is large: the cascade

GIP-0004 shipped CTAM mining. GIP-0003's stated job was one sentence — *make the second dial
move*. **Read this section before anything else**, because it is the only place the shape of the
work is written down, and every other document in this directory is a consequence of one of these
six steps.

Turning memory difficulty into a moving consensus value forced each of the following. None was
foreseen at acceptance; each was discovered while implementing the one before it.

### 1. A scheduled dial must be enforced, and the proof must not consume the claim

If `nMajorWorkCtxSize` is scheduled, validation has to reject a wrong one (`bad-ctam-major`) — and
the proof must run at the *expected* memory size, not the size the header asks for. Previously
CTAM was handed the header's own claimed difficulty, which makes the proof self-referential: a
peer choosing its own cost. That produced the trusted-tuple abstraction.

→ [`spec/02-work-requirements.md`](spec/02-work-requirements.md),
[`spec/06-header-validation.md`](spec/06-header-validation.md)

### 2. The proof needs the parent's CTAM state, so hashing stops being pure

A CTA-SHA256 digest is a function of the header bytes **and** the accumulated context state of that
header's specific ancestry. Verifying an off-tip or side-chain header therefore means navigating
the daemon to a historical state — which means branches, rewind journals, retained lineages, and a
rule about who may move the authoritative trunk.

→ [`architecture/10-trunk-and-branches.md`](architecture/10-trunk-and-branches.md),
[`architecture/11-write-discipline.md`](architecture/11-write-discipline.md)

### 3. If the digest needs a parent, so does the block's *identity*

This is the step that made the change large. Bitcoin Core's entire admission, relay and anti-DoS
design rests on one property: **you cannot name a block without having done its work.** Keeping a
cheap SHA256d "identity hash" alongside an expensive CTA-SHA256 "proof hash" broke that property,
and re-establishing it by auditing every inherited call site is an unbounded task — every future
backport is a fresh chance to reintroduce the same bug.

So `CBlockHeader::GetHash()` was deleted. A block id *is* its proof-of-work digest. The
consequences are mechanical and all landed together: the header pipeline is strictly sequential and
parent-anchored, `headerssync`'s two-phase design lost its premise and was removed, reindex became
an ordered forward walk, and the block index must **store** ids rather than derive them.

→ [`spec/03-block-identity.md`](spec/03-block-identity.md)

### 4. Varying cost-per-attempt breaks a chainwork that counts attempts alone

Two branches that crossed a retarget boundary through different blocks can legitimately sit on
different memory dials. Under Core's formula they can report equal chainwork at unequal real cost,
so a branch that ran cheaper could outcompete one that cost strictly more. Chain selection's one
job is to track cost, so `GetBlockProof` gained the memory factor.

That in turn *forced* a consensus maximum on the dial — the multiplier is a shift, and a shift
width bounded only by one daemon build is not a bound — and it made presync's unproven claimed work
an inflation vector worth up to 2³⁶.

→ [`spec/05-chainwork.md`](spec/05-chainwork.md), [`analysis/presync.md`](analysis/presync.md)

### 5. BNG is the CTAM daemon's only controller, so it must not race itself

The CTAM trunk is *daemon* state, not process state. `cs_main` excludes nothing on that side. When
hashing a header observes `409 tip-mismatch`, it means two parts of BNG issued conflicting
instructions to a daemon that has no scheduler of its own — a controller bug, not a condition to
handle.

→ [`architecture/12-orchestration.md`](architecture/12-orchestration.md),
[`architecture/14-locking.md`](architecture/14-locking.md)

### 6. Every one of the above changes the digest, so every block hash changes

Twice so far. Each time: re-mine every network's genesis, update `chainparams.cpp`, invalidate
every cached functional datadir and persisted CTAM state directory, and re-derive every hard-coded
hash and serialized-size constant in both suites. The recurring failure pattern is written down
once, deliberately, so it is not re-diagnosed from scratch on the third occasion.

→ [`tests/header-change-playbook-aka-broken-tests.md`](tests/header-change-playbook-aka-broken-tests.md)

---

## Specification

Normative documents, in dependency order. Each states what is true; none carries status or a work
list.

| | Document | Defines |
|---|---|---|
| 00 | [`spec/00-two-dials.md`](spec/00-two-dials.md) | The model: one PoW, two cost dimensions, why they alternate |
| 01 | [`spec/01-retarget-schedule.md`](spec/01-retarget-schedule.md) | Week parity, the two retarget rules, clamps, floor and ceiling, carry-forward |
| 02 | [`spec/02-work-requirements.md`](spec/02-work-requirements.md) | `WorkRequirements`, the three-layer proof check, digest byte order |
| 03 | [`spec/03-block-identity.md`](spec/03-block-identity.md) | Block id == PoW hash; anchoring; where SHA256d still applies |
| 04 | [`spec/04-header-format.md`](spec/04-header-format.md) | BNG header v2 (119 bytes), `nHeight` semantics, `bad-height` |
| 05 | [`spec/05-chainwork.md`](spec/05-chainwork.md) | `GetBlockProof` over both dials, `GetBlockEnergyProof`, the consensus maximum |
| 06 | [`spec/06-header-validation.md`](spec/06-header-validation.md) | `ContextualCheckBlockHeader` ownership, order, typed outcomes, cannot-tell |
| 07 | [`spec/07-p2p-headers.md`](spec/07-p2p-headers.md) | The header prefilter: what it proves, what it may never punish |
| 08 | [`spec/08-genesis-and-height-zero.md`](spec/08-genesis-and-height-zero.md) | Genesis is height 0 and is mined like any block; the trunk's initial state has *no* height. Every site that conflates the two, and the fix |
| 09 | [`spec/09-trunk-hash-adoption.md`](spec/09-trunk-hash-adoption.md) | Adopting CTAM 0.7.0's `trunk_hash`: computing S0 in C++, `CtamIsAtInitialState()`, and the edits in dependency order |

## Architecture

How the CTAM layer is driven. Not consensus, but consensus depends on it behaving.

| | Document | Covers |
|---|---|---|
| 10 | [`architecture/10-trunk-and-branches.md`](architecture/10-trunk-and-branches.md) | Trunk vs branch, sparse overlays, the rewind journal, state reachability, resize |
| 11 | [`architecture/11-write-discipline.md`](architecture/11-write-discipline.md) | Who may move the trunk, and why verification never does |
| 12 | [`architecture/12-orchestration.md`](architecture/12-orchestration.md) | The controller: ordering across connect, disconnect, reorg, epoch boundary, mining job lifecycle |
| 13 | [`architecture/13-startup-and-persistence.md`](architecture/13-startup-and-persistence.md) | Reconcile, `-ctamverifychain`, `RecheckRecentBlockProofs`, the derived-cache contract |
| 14 | [`architecture/14-locking.md`](architecture/14-locking.md) | Lock inventory, ordering, and the rule that hashing must never see `TRUNK_MOVED` |
| 15 | [`architecture/15-chain-rebuild.md`](architecture/15-chain-rebuild.md) | `-reindex` / `-loadblock`: rebuilding identity from bytes, and why fast-forward cannot do it |
| 16 | [`architecture/16-trunk-hash-and-overlays.md`](architecture/16-trunk-hash-and-overlays.md) | Hashing an overlay more than once: identical ids, divergent `trunk_hash`, and why every committing path now spends one commit per block |

## Rationale, analysis, tests

- [`rationale/decisions.md`](rationale/decisions.md) — every decision, dated, with the argument and
  (where applicable) the argument it superseded. Reversals append; they do not overwrite.
- [`analysis/`](analysis) — explicitly **non-normative**. Reachability of CTAM state
  ([`ctam-overlay-reachability.md`](analysis/ctam-overlay-reachability.md)), the presync gap
  ([`presync.md`](analysis/presync.md)), and a runnable model of the memory dial
  ([`model/`](analysis/model/README.md)).
- [`tests/`](tests/README.md) — scenario designs, the shared harness, the header-change playbook,
  and the working history of how the suite got here.

## What landed, and what is open

Two files, and only two:

- **[`ChangeLog.md`](ChangeLog.md)** — the append-only record of everything GIP-0003 changed.
  Authoritative for *what landed*.
- **[`STATUS.md`](STATUS.md)** — the single tracker. Authoritative for *what is open*. Every item
  has a stable id. **No other document in this repository may carry a GIP-0003 work list or
  checkbox**, including the repository-root [`TODO`](../../../../TODO), which links here.

## How to write in this directory

Five rules. They are not style preferences — each one is a specific failure this GIP already had.

1. **One status line per document**, from a fixed vocabulary: `normative` / `architecture` /
   `analysis` / `rationale (dated)` / `archived`. Nothing else.
2. **No checkboxes or work lists outside [`STATUS.md`](STATUS.md).** Designating a *preferred* home
   is not enough — one document declared itself "the single tracking home" and three more lists
   appeared anyway.
3. **No "current code status as of ⟨date⟩" sections.** They are the largest single source of drift
   here; one sat unchanged for three weeks while claiming a shipped function did not exist. Point at
   a test or a code path instead — those fail loudly when they rot.
4. **Reversals append; they do not overwrite.** A superseded decision keeps its text, gains a forward
   pointer, and the new entry states what the old argument got wrong. The chainwork reversal in
   [`rationale/decisions.md`](rationale/decisions.md) §5.2 is the worked example.
5. **Archived means truncated.** An archived document becomes a stub with a section→destination map,
   or is banner-marked as a record. A retired 600-line file left un-flagged ends up cited as an
   authority by four live documents, which is what happened.

And one standing rule from [`CLAUDE.md`](../../../../CLAUDE.md) that this material keeps
violating: **claims about cost must be measured.** Two separate performance objections here were
asserted, propagated, and later retracted. If it is not benchmarked, say so.

## Backwards compatibility

None, and none is attempted. BNG is pre-launch: this is a clean break, not an activation. There is
no `nVersion` bit, no deployment window and no dual-parse path. Old block files, indexes, CTAM
state directories, test chain caches and genesis constants are invalid and are regenerated.

## Security considerations

- Week parity comes from parent median time past, never a miner-controlled field.
- Both dials are consensus-determined from the parent chain; a miner cannot pick either, and cannot
  buy chainwork with a memory choice.
- Chain selection prices both dials. The accepted centralisation trade this creates — a
  RAM-rich miner both evicts competitors and scores double weight — is argued and accepted in
  [`spec/05-chainwork.md`](spec/05-chainwork.md); the lever if it proves too strong is the exponent
  step cap, not the chainwork formula.
- A verification that cannot reach the state it needs returns **cannot tell**, never *invalid*.
  Calling `Misbehaving()` on a cannot-tell would let an attacker get honest peers banned. This rule
  is load-bearing in every layer and is restated wherever a verdict is produced.
- The header prefilter is a prefilter. It bounds what a peer may *claim*; it is not proof that any
  work was done. The residual gap is confined to PRESYNC and is written up in
  [`analysis/presync.md`](analysis/presync.md).

## Relationship to other GIPs

- **GIP-0004** supplies the CTAM REST mining interface this builds on.
- **GIP-0009** (history MMR root) uses the same contextual-validation pattern and takes block ids
  as its leaves; it is an independent consensus rule.

## Changelog

- 2026-03-23: drafted
- 2026-03-23: accepted
- 2026-07-14: implementation plan rewritten against the delivered GIP-0004 code; the two-lane
  `nMemBits` model withdrawn
- 2026-08-03: specification rewritten around the implemented model; directory reorganised by
  subject; all work tracking consolidated into [`STATUS.md`](STATUS.md)
