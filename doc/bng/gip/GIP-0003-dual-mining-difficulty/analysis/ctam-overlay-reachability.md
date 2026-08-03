# CTAM overlay reachability: fast-forward vs. rewind

**Analysis. Not normative.** Kept because it is the argument of record for three things that are
now settled elsewhere, and because its open problems are still open.

The analysis answers three questions:

1. Does Bitcoin Core actually validate that the winning chain took the *hardest* path, or only that
   it is the longest? (§1)
2. Why does headers sync move 2000 headers at a time, and why is it two-phase? (§2)
3. When exactly does BNG need a CTA-SHA256 digest, and what orchestration does that force? (§3–§5)

## What came out of it

| Finding | Where it lives now |
|---|---|
| Chainwork must price both dials; the consensus maximum follows; the energy-only proof splits off | **[`../spec/05-chainwork.md`](../spec/05-chainwork.md)** — §7 of this document, moved out verbatim |
| Full-chain verification as save → reset → replay on the one daemon | Implemented as `-ctamverifychain`; see [`../architecture/13-startup-and-persistence.md`](../architecture/13-startup-and-persistence.md) and §8.7 below |
| A fast-forward instance, with admission control | **Conditional and open** — [`../STATUS.md`](../STATUS.md) P-04, P-05 |
| A work gate for PRESYNC | **Open** — [`../STATUS.md`](../STATUS.md) P-04. §8.6 shrinks the whole FF programme to this one consumer |

**Two corrections to the text below, made after it was written.** §1.3 describes chainwork as
`nBits`-only and calls the asymmetry an open problem; that was closed by the change now specified in
`spec/05-chainwork.md`. And §2.4's claim that the presync parent *"lives only inside
`HeadersSyncState`, never in the block index"* is too strong: the chain's **start** is always a
`CBlockIndex*`; it is the per-header parents after the first message that are absent
([`presync.md`](presync.md) §9).

**One framing correction that matters more than either.** §6 OP1 presents a cost measurement as the
gate on whether presync verification is possible. It is not. The real gate is that a CTAM branch
fixes its context size at creation and cannot replay across a context-size transition — a
segmentation problem, which no measurement resolves ([`presync.md`](presync.md) §5.2).

---


## 1. "Longest chain" is a misnomer, and the hardest-path check does exist

### 1.1 Selection is by accumulated work, not by height

`CBlockIndex::nChainWork` (`src/chain.h:165`) is a running sum of per-block work:

```c++
// src/chain.cpp:126
arith_uint256 GetBlockProof(const CBlockIndex& block)
{
    arith_uint256 bnTarget;
    bnTarget.SetCompact(block.nBits, &fNegative, &fOverflow);
    ...
    return (~bnTarget / (bnTarget + 1)) + 1;     // ≈ 2^256 / (target + 1)
}
```

That value is the expected number of hash attempts a block at that target costs. `FindMostWorkChain`
(`src/validation.cpp:3261`) picks the candidate with the greatest `nChainWork`, never the greatest
height. A chain of 10 hard blocks beats a chain of 100 easy ones. So "longest chain" in the
folklore sense is already "hardest path" in the arithmetic — height never enters chain selection.

### 1.2 The part that is easy to miss: you cannot *claim* work you did not do

The concern behind the question is the right one — `nChainWork` is computed from each header's own
`nBits`, and `nBits` is a field the peer writes. If a peer could put an easy `nBits` in a header
and still have it counted, or a *hard* `nBits` without having paid for it, chain selection would be
gameable.

Two independent mechanisms close that, and neither is in the chain-selection code, which is why it
is not obvious from reading `FindMostWorkChain`:

- **The schedule check.** `ContextualCheckBlockHeader` (`src/validation.cpp:4261`) requires
  `block.nBits == expected.nBits`, where `expected` is derived from *that branch's own* ancestry —
  its retarget-window timestamps and its parent's median time past. A branch cannot choose its own
  difficulty. In BNG this is the `WorkRequirements` tuple and it also binds `nMajorWorkCtxSize`
  (`bad-ctam-major`) and `nMinorWorkRounds` ([ChangeLog.md](../ChangeLog.md) §2.1–§2.3).
- **The work check.** The block must actually hash below that target. In Core,
  `CheckProofOfWork(header.GetHash(), nBits, …)`. In BNG, the CTA-SHA256 digest computed by CTAM
  against the parent's retained state.

Together: `nBits` is forced to the value the branch's history demands, and the block must meet it.
Chainwork can then be a naive sum, because every summand has already been proven.

So the hardest-path property is real, but it is **distributed**: per-header schedule enforcement,
per-header work proof, and only then an aggregate comparison. There is no single function that
checks "did this chain follow the hardest path" — the invariant is maintained by never admitting a
header that did not.

### 1.3 Where BNG breaks the symmetry, and why it is an open problem

Chainwork in BNG is computed from `nBits` alone. `nMajorWorkCtxSize` contributes nothing, by
design ([energy-vs-mem.md](../spec/00-two-dials.md); [plan.md](../rationale/decisions.md) §5.2) — a per-block
joules-to-bytes exchange rate on the chain-selection path was rejected.

That decision has a consequence worth writing down explicitly, because §1.2's neat argument does
not fully survive it:

**Two competing branches can have equal chainwork and unequal real cost.** The memory dial is
forced by `GetNextCtamMajor` from branch-local history, so no branch picks it freely — but two
branches that crossed a retarget boundary through *different* blocks can legitimately land on
different memory dials. The branch that landed one step lower paid half as much per attempt for
the same claimed chainwork.

The magnitude is bounded — one exponent step is 2×, the dead zone means most weeks move nothing,
and reaching a `−1` requires the branch's retarget window to actually show slow blocks. It is not
a break. But it is a real asymmetry between *what chain selection measures* and *what the chain
cost to produce*, and it is the one place where BNG's two-dial model is strictly weaker than
Bitcoin's one-dial model at the consensus layer.

**This is C1, and §7 specifies the fix**: `GetBlockProof` gains the memory factor, so chainwork
measures *attempts × cost per attempt* rather than attempts alone. The rest of this section
describes the state of the code before that change.

---

## 2. Why 2000 headers, and why headers sync is two-phase

### 2.1 The 2000

```c++
static const unsigned int MAX_HEADERS_RESULTS = 2000;   // src/net_processing.h:48
```

It is the maximum number of headers one `headers` message may carry. Nothing deep — it bounds the
message size and the per-message work. At Core's 81-byte headers that is ~162 KB; at BNG's
119-byte v2 headers it is ~238 KB.

The reason it *matters* is what the protocol does **not** offer: there is no message that says
"my chain has X total work." The only way to learn a peer's chain work is to fetch its headers and
add up `GetBlockProof` over them. So for a chain longer than 2000 blocks you are necessarily
making many round trips before you know whether the chain is even worth having.

### 2.2 The DoS that creates

From the design comment (`src/headerssync.h:64-77`):

> If a peer's chain has more than 2000 blocks, then we need a way to verify that the chain actually
> has enough work on it to be useful to us […] before we commit to storing those headers in memory.
> Otherwise, it would be cheap for an attacker to waste all our memory by serving us low-work
> headers (particularly for a new node coming online for the first time).

A fresh node has no chain to compare against, so it must consider any offered chain. An attacker
who can make headers cheaply can make a node store millions of them.

### 2.3 Core's answer: download twice, commit once

`HeadersSyncState` (`src/headerssync.cpp`) splits the sync:

- **PRESYNC** — stream the whole chain, validate proof-of-work on each header, accumulate
  chainwork, and store **one salted bit per `HEADER_COMMITMENT_PERIOD = 632` headers**
  (`src/headerssync.cpp:16`). Headers themselves are discarded. Memory is ~1 bit per 632 blocks.
- **REDOWNLOAD** — once accumulated work clears the anti-DoS minimum, download the chain again,
  this time checking each header against the stored commitments, buffering
  `REDOWNLOAD_BUFFER_SIZE = 15009` headers (~23.7 commitments, `src/headerssync.cpp:20`) so a
  header only enters the block index once enough verified commitments sit on top of it.

The commitments exist to stop a bait-and-switch: show the honest high-work chain in phase 1, then
serve cheap headers in phase 2.

### 2.4 **The premise of PRESYNC does not hold for BNG**

This is the load-bearing observation of this document.

Phase 1's entire security rests on one sentence in the design comment:

> we can calculate the work on the chain as we go (just by checking the `nBits` value on each
> header, and validating the proof-of-work).

Core can do that because its work digest is `header.GetHash()` — SHA256d of the header, computable
with no parent, no height, no chain state. Producing a header whose *own hash* is below even a
self-chosen target costs real work, so PRESYNC's accumulated chainwork is backed by expenditure
even before any difficulty schedule is checked.

**BNG has no such digest.** The header's SHA256d hash is its *identity*, not its proof
([idenity-hash-vs-pow-hash.md](../spec/03-block-identity.md)); the proof is a CTA-SHA256 digest that
requires the parent's CTAM state. During PRESYNC the parent lives only inside `HeadersSyncState`,
never in the block index, so `GetBranchPeriodWorkRequirementsForHeaderBatch` returns *cannot
prefilter* and only compact-target sanity is applied
([only-partial-anti-DoS.md](../spec/07-p2p-headers.md), table row 2).

Consequence: **BNG's PRESYNC accumulates claimed chainwork that nobody has proven.** An attacker
can synthesise headers with a plausible tuple at zero cost and make a syncing node spend bandwidth
and commitment memory on a chain that was never mined. Core's anti-DoS gate is, at this point in
BNG, an accounting exercise.

Note what this does *not* say: once headers reach `AcceptBlockHeader`, `ContextualCheckBlockHeader`
does run the full CTAM verification, so nothing invalid gets into the index. The gap is confined to
PRESYNC — the phase whose only job is to be cheap to reject.

### 2.5 A correction to the folklore about round-trip counts

It is sometimes said that verifying a 2000-header batch would need 2000 daemon round trips and is
therefore out of the question. Two things are wrong with that framing.

First, **BNG already pays it on the accept path.** Every header entering the index goes through
`ContextualCheckBlockHeader` → `CheckCtamProofOfWork` (`src/validation.cpp:4269`) → `VerifyHeader`.
A 2000-header batch that connects is already 2000 verifications. The prefilter does not avoid them;
it only saves the ones that fail the tuple check.

Second, the cost has never been measured, and per [CLAUDE.md](../../../../../CLAUDE.md) it may not
be asserted. A ctam branch is a sparse overlay, `clone_from` chains hashes on one ctam branch, and
`last_ctx_seed` carries sliding-window continuity across calls — 2000 sequential CXOR runs on one
branch is not 2000 independent setups. Whether that is affordable is an experiment, not an opinion.

---

## 3. When does BNG actually need a CTA-SHA256 digest?

Exactly two places today:

| Site | Needs | Notes |
|---|---|---|
| `ContextualCheckBlockHeader` → `CheckCtamProofOfWork` (`src/validation.cpp:107,4269`) | parent height, parent hash, parent `nMajorWorkCtxSize`, parent index, active tip | every header accepted into the index |
| Mining (`CreateNewBlock` / the CTAM job) | the tip's next-child context | producer barrier, `EnsureProducerReady` |

Everything upstream — the batch prefilter, `HasValidProofOfWork`, headerssync — checks *claims*
only. There is no third place, and adding one is what §5 is about.

The signature is the whole problem:

```c++
backend->VerifyHeader(block, expected, consensus,
                      pindexPrev->nHeight, pindexPrev->GetBlockHash(),
                      pindexPrev->nMajorWorkCtxSize, pindexPrev,
                      chainman.ActiveChain().Tip());
```

To verify header `H` you must present CTAM with the state **as it was after `H`'s parent**. That
state is not addressable by height alone — it is the accumulated result of every CXOR mutation
along that specific branch from genesis. So the question "can I verify this header?" is really
"can I reach that state?"

---

## 4. The four ways to reach a required CTAM state

| # | Route | Precondition | Cost shape |
|---|---|---|---|
| A | **Trunk is already there.** Parent is the CTAM trunk's checkpoint. | steady-state tip advance | none |
| B | **Branch from the trunk.** Parent *is* the trunk; fork a branch and hash on it. | same as A | one branch, no trunk mutation |
| C | **Rewind then branch.** Parent is an ancestor within the retained journal; rewind a branch back to it, then hash. | fork depth ≤ `rewind_usable_depth` | `O(fork depth)` |
| D | **Fast-forward from scratch.** Parent is unreachable by C; replay the branch from genesis (or a snapshot) into a fresh context. | none | `O(chain length)`, or `O(distance to snapshot)` |

A–C are implemented (`src/node/ctam_sync.cpp`, `EnsureCtamAlignedTo`, `CommitReorgPivot`,
`RewindBranch`). **D is not**, and today its absence is papered over by
`EnsureCtamAlignedTo`'s reset-and-replay of the *trunk* from genesis
(`src/node/ctam_sync.cpp:125`) — which is destructive to every other branch, serialises against
mining, and is the wrong tool for answering a speculative question about a chain we may not adopt.

The `add-block-height-into-header` change makes A–C cheaper to *address* (the height is on the
header, so "which journal entry / which depth" is a subtraction rather than an index walk), and
raising the journal to 288 widens C. Neither creates D. Both have since landed; C is now 18×
wider, at a measured ~1.78 MiB of retained overlay per journal entry
([add-block-height-into-header.md](../spec/04-header-format.md) §4.2.3). Note that C's
condition is still `fork depth ≤ rewind_usable_depth`, not `≤ 288`: the configured depth is a
ceiling on the usable one, never a promise.

---

## 5. The fast-forward instance

### 5.1 When D is genuinely forced

Rewinding backwards is not always enough, and the cases are not exotic:

- **A fork older than the journal.** 288 blocks of runway is two days; a chain offered from further
  back has no rewind path.
- **A branch that never touched our trunk.** During IBD, or when a peer offers a chain that
  diverges before anything we have committed, there is no common ancestor *in CTAM* to rewind to,
  even if the block index knows the headers.
- **PRESYNC verification (§2.4).** By construction the parents are not in the index, so there is no
  state to rewind from — only a chain to replay forward.
- ~~**Full validation from genesis.**~~ `-reindex`, a corrupted CTAM state directory, or a
  deliberate audit. **Struck** — §8.7 shows this case is better served by save/reset/replay on the
  one daemon, since the node is not required to keep operating while it runs.

In all of these the operation is not "go back" but "build forward from a known-good origin."

### 5.2 Shape of the proposal

A **fast-forward instance (FF instance)** is a CTAM machine created for one question:

1. **Seed** — from the zero state at genesis, or from a persisted snapshot at some height
   (which does not exist yet; see [add-block-height-into-header.md](../spec/04-header-format.md)
   §4.6).
2. **Replay** — feed the candidate chain's headers in order, one CXOR run per header, on one
   branch with `clone_from` continuity. Each step both *checks* the digest against the header's
   claimed target and *produces* the state for the next.
3. **Answer** — valid / invalid / how much verified work.
4. **Discard** — the normal ending. Most FF work is speculative: the chain loses, and everything
   the instance computed is thrown away.

Point 4 is not a failure mode. It is the *expected* outcome, and designing for it is the whole
difference between this and the existing trunk machinery. The trunk is a cache of the chain we
believe in; an FF instance is a scratchpad for a chain we are still deciding about.

### 5.3 It breaks "one CTAM daemon per node"

The current invariant is one backend per node (`NodeContext::ctam_mining`,
[ChangeLog.md](../ChangeLog.md) §4). An FF instance is a second machine with a second context
allocation, and there may be several at once — one per competing chain under evaluation.

So the rule becomes: **one authoritative daemon per node, plus zero or more disposable FF
instances under a manager.** The manager owns:

- creation, with an admission policy (how many concurrent, at what context size);
- lifetime and forced cancellation when the question stops mattering — a tip change, a better
  chain, a peer disconnect;
- isolation, so an FF instance can never commit to the authoritative trunk;
- teardown, including reclaiming the context allocation promptly.

The isolation requirement is the important one and it is easy to state precisely: **an FF instance
has no commit path.** It answers questions; it never becomes the trunk. If its chain wins, the
authoritative daemon reconciles by the normal route (C, or D on the trunk) — the FF instance's
computed state is not promoted, because promoting it would make a speculative machine
authoritative and there is no audit trail for that.

That is wasteful — the work is done twice when the chain wins — and it may be the right trade
anyway, since chains that win are rare relative to chains that are merely evaluated. Whether the
FF state can be safely adopted rather than recomputed is §6, OP4.

### 5.4 Explicitly out of scope here

Memory bounding. `N` concurrent FF instances at `2^ctx_size` bits each is obviously a hard
constraint — at ctx 33 a single instance is 1 GiB — and it will dominate the admission policy. It
is deliberately ignored in this document so the orchestration shape can be discussed first.

---

## 6. Open problems

Read with §8, which narrows these considerably: **OP2–OP5 are all conditional on OP1** and dissolve
if PRESYNC verification is not pursued. OP6 is resolved by §7. Only OP1, OP7 and OP8 stand on their
own.

**OP1 — PRESYNC has no work gate (§2.4).** The biggest hole. Options, none costed:
*(a)* verify the presync chain with an FF instance, contiguously, one CXOR run per header — the
only sampling-friendly structure would be a snapshot per commitment period, which does not exist;
*(b)* carry a trusted branch-period cursor inside `HeadersSyncState`, segmented at retarget
boundaries, so at least the tuple is bound across messages
([only-partial-anti-DoS.md](../spec/07-p2p-headers.md) closing paragraph) — stronger claim checking,
still not a work proof; *(c)* accept the gap and rely on `nMinimumChainWork` plus bandwidth limits.
The measurement in §2.5 decides whether (a) is even on the table.

**OP2 — What seeds an FF instance?** Genesis is correct and `O(chain length)`. A snapshot makes it
`O(distance)` but needs snapshot infrastructure that does not exist. Without it, every FF instance
for a deep fork replays the entire chain, which likely rules out FF for exactly the cases §5.1 says
need it most.

**OP3 — Admission and cancellation policy.** How many FF instances, chosen how, cancelled when?
A peer can cheaply propose many distinct chains; if each spawns an instance, the manager is itself
the DoS surface. Some binding to claimed chainwork or to peer reputation is needed, and any such
binding inherits OP1's problem that the claim is unproven.

**OP4 — Can a winning FF instance's state be adopted?** §5.3 says no, recompute. If it could be
promoted safely, the cost of FF verification would be paid once rather than twice. The obstacle is
provenance: the trunk's checkpoint metadata is what makes its state auditable, and a speculative
machine has no equivalent. Possibly solvable with a commit path that re-derives rather than trusts.

**OP5 — Concurrency with the existing lock discipline.** Today validation may hold `cs_main` then
the verification-generation mutex, and never takes the trunk mutex
([trunk-write-discipline.md](../architecture/11-write-discipline.md)). FF instances add a third resource. The
invariant to preserve is that no consensus path blocks on an FF instance's progress — an FF
instance must be pollable and abandonable, never a barrier.

**OP6 — Chainwork does not price the memory dial (§1.3). → RESOLVED, specified as C1 in §7.**
`GetBlockProof` becomes `attempts << (nMajorWorkCtxSize − 27)`, so a memory step is worth the 2× it
actually costs. Two consequences survive as work rather than as questions: it forces a consensus
maximum for the dial (C2, §7.4), and it requires splitting the energy-only proof back out for time
estimation (C3, §7.6). The FF interaction remains: an FF instance verifying a competing branch must
use *that branch's* dials, which is exactly the state it does not have until it replays — and with
C1 those dials now also determine the branch's chainwork, so an unreplayed branch's *claimed* work
is one more thing that cannot be trusted before verification.

**OP7 — What is the right answer for a chain we cannot evaluate?** Today an unreachable CTAM state
yields `BRANCH_STATE_MISMATCH` — *cannot tell* — and `Misbehaving()` is correctly withheld. If FF
instances exist but are refused by the admission policy, the same *cannot tell* is returned for a
policy reason rather than a structural one. That must not become a lever an attacker can pull to
make a node ignore a legitimate chain.

**OP8 — Determinism of a replay. → SETTLED for the trunk, 2026-08-02.** An FF replay must produce
bit-identical state to the original mining path, including every resize transition applied in chain
order. Any divergence turns a valid chain into an apparently invalid one.

`feature_dual_pow.py` phase G now demonstrates it end to end on the one thing that could carry a
divergence: `-ctamverifychain` (§8.7) resets the trunk to the zero state and rebuilds the
whole chain, re-proving every header against the state the rebuild produced for its parent. The
chain phases A–F build carries both retargets and the ordered 27 → 28 → 29 → 28 → 29 context
transitions this open problem names, and all 28 blocks re-prove. A single bit that a resize
reproduced differently would flip a digest and fail its target, so this is a per-block, 256-bit
assertion rather than one comparison at the tip — which is as much as the CTAM surface allows,
since it exposes no state digest to diff directly.

Two limits, stated so nobody reads more into it: the demonstration is on a 28-block regtest chain,
not at scale; and the negative direction is untested — nothing lets a test perturb trunk bits and
watch the check report a divergence. If an FF *instance* is ever built (OP1), its replay is a
different code path and inherits none of this.

---

## 7. Chainwork — moved

> **Moved to [`../spec/05-chainwork.md`](../spec/05-chainwork.md), which is normative.**
>
> This section specified C1 (`GetBlockProof` prices both dials), C2 (the consensus maximum that the
> shift width forces) and C3 (splitting off `GetBlockEnergyProof`), together with the argument for
> normalising by a compile-time constant rather than by any chain-wide quantity, the overflow
> arithmetic, and the accepted centralisation trade. All three landed on 2026-08-02.

---

## 8. When does full-chain verification actually arise?

Before answering OP2–OP5, the prior question: **does the trigger exist at all?** It is much narrower
than §4 and §5 imply, and answering it collapses four of the five open problems into one.

### 8.1 The mechanical constraint: branches go forward, only the journal goes back

A branch is a sparse overlay whose reads fall back to the trunk (`BranchState::get_bit` →
`trunk.states`, `ctam/src/state/branch.rs:69-76`). A branch therefore expresses *"trunk state plus
these diffs"*. It can extend **forward** from the trunk's checkpoint arbitrarily far. It cannot
express a state that existed **before** the trunk, because the fallback reads would return the
trunk's present bits, not the historical ones.

That is the one-sentence answer to "why can't I just branch to height 1000": branching is forward
motion from wherever the trunk stands. Going backwards is a structurally different operation —
the rewind journal, which stores what each commit overwrote.

### 8.2 Forward replay is already implemented, and already used

§4's route D is not as absent as it looked. `VerifyHeaderOnce`
(`src/node/ctam_miner.cpp:423`) already does incremental fast-forward:

- **Retained lineage.** `g_verification_branches`, keyed by `(endpoint, parent block hash)`, hands
  header *N+1* the branch left behind by header *N* and clones from it. An ordered header run
  extends **one** lineage — amortised one CXOR run per header, not a replay per header.
- **Genesis is reachable.** `parent_is_zero_state` maps height 0 to CTAM's zero state with a
  checkpoint-less `CreateBranch()`. Verification forward from genesis works today.
- **Lineage replay.** `replay_known_lineage(base, target)` walks `pprev` back to a chosen base and
  replays forward onto a disposable branch, so a side-chain parent is reachable as long as a base
  is.

So BNG already fast-forwards. What is missing is only the case where **no reachable base exists.**

### 8.3 The trigger, stated exactly

> A fast-forward *instance* is required precisely when the needed state is **neither
> forward-reachable from the trunk nor inside the rewind journal** — i.e. when the fork's common
> ancestor with the trunk is deeper than `rewind_usable_depth`.

Every other case is served by machinery that exists.

| Situation | Trunk sits at | Reachable how | Needs an FF instance? |
|---|---|---|---|
| IBD from genesis | zero state | forward | **No** — the retained lineage *is* the fast-forward |
| Steady state, new tip child | the tip | forward | No |
| Shallow reorg (≤ 288) | old tip | journal rewind | No |
| Trunk lagging the index (restart, crash, offline) | behind | forward | No — an expensive forward replay, not a new mechanism |
| `-reindex` | reset | forward | No |
| Deep reorg (> 288) | old tip | **neither** | Yes — but see §8.5 |
| **PRESYNC of an unaccepted chain** | the tip | **often neither** | **Yes** |

### 8.4 What Bitcoin Core does, which is the answer to "why and when check the whole chain"

**Core essentially never re-validates deep history.** Validity is recorded once, per block, in
`CBlockIndex::nStatus` (`BLOCK_VALID_MASK`, `src/chain.h:111-119`); `IsValid(nUpTo)` reads the
cached flag rather than re-deriving anything. At startup Core re-checks **six blocks**
(`DEFAULT_CHECKBLOCKS = 6`, `src/validation.h:75`), not the chain.

BNG removed the PoW recheck from `LoadBlockIndexGuts` entirely
([ChangeLog.md](../ChangeLog.md) §2.5). **That went too far and has been reversed** (2026-08-02):
`RecheckRecentBlockProofs` re-runs the *full* BNG work check over the last `-checkblocks` blocks at
startup, and `-ctamverifychain` (§8.7) covers the whole chain on demand.

Full-chain validation happens in Core exactly three times, and all three are **forward, once, from
a known origin**:

1. **IBD** — validate from genesis as headers and blocks arrive.
2. **`-reindex`** — rebuild the index from block files.
3. **assumeutxo background validation** — validate the history below a snapshot while operating on
   the snapshot.

None of them is a look-back. There is no operation in Core shaped like *"recompute the proof of
work of block 1000 while standing at height 900,000"*, and there should be none in BNG. The
height-1000 example is not a case the design has to serve — it is a case the design should make
impossible to need.

### 8.5 The deep-reorg row is not a real requirement

A fork diverging more than 288 blocks back requires its author to have produced more work than the
honest chain over that whole span. At a 1000-block divergence that is ~1000 blocks of competing
work; at the height-1000-versus-900,000 example it is 899,000 blocks. That is not a DoS vector to
engineer around — it is the majority-hashpower scenario, in which the chain has already lost and no
verification strategy helps.

What the deep-reorg row *does* justify is the bounded-reset work already recorded in
[add-block-height-into-header.md](../spec/04-header-format.md) §4.6: if it ever happens, the
recovery should be `O(distance to a snapshot)` rather than `O(chain length)`. That is a
robustness improvement, not an FF instance.

### 8.6 Conclusion: OP2–OP5 are conditional on OP1

Strip out the cases that existing machinery serves and the cases that only occur under
majority hashpower, and exactly one genuine consumer of an FF instance remains: **verifying a chain
we have not accepted, during PRESYNC, which by construction may not descend from our trunk**
(§2.4). That is precisely the "no reachable base" condition of §8.3.

Therefore:

- **If OP1 is not pursued**, the FF instance is not needed and OP2 (seeding), OP3 (admission),
  OP4 (adopting FF state) and OP5 (lock discipline) dissolve with it.
- **If OP1 is pursued**, all four become live simultaneously and must be designed as one bundle.

They should be decided together as a single go/no-go on PRESYNC verification, not picked off
individually. The gate on that decision is the measurement in §2.5 — whether verifying a
2000-header run on one retained lineage is affordable — and nothing else should be built until that
number exists.

**Decision recorded:** if the bundle proceeds, it proceeds **with** an admission policy (OP3), not
without one. An unbounded FF manager is a cheaper DoS surface than the one it defends against.

### 8.7 Full-chain verification without a second instance

> **Status: implemented, 2026-08-02.** `-ctamverifychain` →
> `VerifyCtamChainByReplay` (`src/validation.h`, `src/validation.cpp`), called from `AppInitMain`
> beside the one-time reconcile. OP8's prerequisite was settled first, by
> `feature_dual_pow.py` phase G. What the implementation had to decide beyond this section is in
> §8.7.1; [ChangeLog.md](../ChangeLog.md) §2.5.1 is the record.

There is a second approach to full-chain verification that needs no FF instance at all: **save the
state, reset the trunk to zero, replay the whole chain on the one daemon, restore.** Every piece
already exists in the CTAM 0.5 surface — `AdminSaveState`, `AdminReset`, `AdminLoadState`
([ChangeLog.md](../ChangeLog.md) §6).

It is the better answer for what it covers, because it keeps the one-daemon invariant, needs no
manager, no admission policy, and no second context allocation. But it carries one constraint that
fixes its trigger completely.

**The node is blind while it runs.** With the trunk away from the tip, mining cannot produce
(`EnsureProducerReady` needs the tip's next-child context) and inbound header verification cannot
resolve. The node is out of consensus service for the entire replay — `O(chain length)`.

That is not a defect; it is the same trade Core makes. **`-reindex` is exactly this operation**:
stop, rebuild forward from the origin, come back. Core does not re-verify during normal operation
(§8.4), and neither should BNG.

So the two mechanisms partition cleanly, and neither competes with the other:

| Need | Mechanism | Node keeps operating? |
|---|---|---|
| Full-chain audit, or recovery from suspected corruption | save → reset → replay → restore, on the one daemon | **No** |
| Verify a chain we have not accepted, while running | FF instance (§5) | Yes |

This removes the "full validation from genesis" bullet from §5.1 — that case belongs here, not to
FF — and shrinks the FF programme to PRESYNC alone.

**What full-chain verification actually proves, which decides when to run it.** The trunk is a
derived cache, never authoritative
([persistence-n-reconciliation.md](../architecture/13-startup-and-persistence.md), Contract #1). Replaying it
from the headers proves the *cache matches the headers*. It does not re-establish that the headers
are valid — that was settled when each was accepted, and is recorded per block in `nStatus`
(§8.4). So this is a **cache-integrity check**, the CTAM analogue of `-checklevel`, not a consensus
re-validation.

That resolves both open questions in one stroke:

- **When to run it.** On operator demand; after a crash that left persistence known-dirty; on
  suspicion of corruption. **Not on reorg, not on startup routinely, not on a timer.** A startup
  flag in the shape of `-reindex` is the right interface.
- **What to believe if the replay disagrees with the saved state.** The replay, unconditionally.
  Headers are the authority and the trunk is derived from them, so a disagreement means the trunk
  was wrong. There is no ambiguity to arbitrate — but the divergence must be logged loudly, because
  the other explanation is a replay-determinism bug (OP8), and silently adopting either answer
  would hide it.

**Prerequisite: OP8 must be settled first.** This operation destroys a working trunk before it
builds the replacement. Offering it while replay determinism is unverified means a determinism bug
presents as chain corruption, with the evidence already deleted. Sequence: prove bit-identical
replay, then durably `AdminSaveState` with `fsync=true`, then reset — and run the whole thing
before `connman->Start()`, like the existing one-time reconcile in `AppInitMain`
([ChangeLog.md](../ChangeLog.md) §4.4). *Done in that order: OP8 is settled by `feature_dual_pow.py`
phase G, and the whole call sits in that same startup window.*

#### 8.7.1 What the implementation decided that this section did not

Four things this section leaves open, resolved in code and recorded here so the spec and the tree
say the same thing.

**"Disagrees with the saved state" had to be given an observable meaning.** Nothing in the CTAM
surface exposes a state digest, and `AdminSaveState` writes only to the configured state path, so
there is no way to hold two states side by side and diff them. What *is* observable is a header's
CTA-SHA256 digest. So `ReplayAndCommitRun` grew an optional per-step observer, and the audit checks
every header's digest against its own period's requirement at the moment the state that produced it
comes into existence. A plain replay would rebuild *a* trunk and prove nothing. This is stronger
than a diff at the tip would have been — a 256-bit assertion per block, and the first place a
divergent bit touched a CXOR run is the height it names.

**A divergence does not stop the replay.** The state transition does not depend on the digest, so
the run carries on to the tip and the node is left with an aligned trunk instead of a stump. First
ten divergent heights logged individually, the rest counted, then startup stops with an `InitError`
that names both explanations and says the rebuilt state was kept. Deciding *not* to invalidate any
block follows directly from this being a cache-integrity check.

**The stateless half of the rule is separated out and treated differently.** `CheckHeaderProofOfWork`'s
pure half runs ahead of each chunk's replay. It touches no daemon and no state, so a failure there
is block-index corruption outright — not something a replay could weigh in on — and the run aborts
without building a trunk on top of it.

**"Restore" turned out to cost nothing.** The save is not something to load back from: `AdminReset`
with `persist=true` overwrites the same file by design (§8.7's own citation of the reset-and-replay
contract). Its real value is the failure it can still report — an unwritable state directory is
discovered with the trunk intact, before anything is destroyed. After that point an abort leaves a
*shorter prefix of the same chain*, which `EnsureCtamAlignedTo` finishes by replaying forward on
the next start. There is no separate restore path, and therefore none to get wrong.
