# Header presync in BNG

**Status:** analysis only. Nothing here is implemented, and nothing here should be implemented
yet — see §8 for why this is deliberately the last item.

This document says what BNG's header presync phase actually checks today, which of its gaps are
real, which supposed gaps are not gaps at all, and what each planned-but-unlanded change does to
the picture. Every claim is tied to code.

---

## 1. What presync is for

`HeadersSyncState` (`src/headerssync.cpp`) exists for one purpose: a node must decide whether a
peer's chain is worth storing **before** it stores it. Headers arrive 2000 at a time
(`MAX_HEADERS_RESULTS`), and there is no protocol message that says "my chain has X total work",
so the only way to learn a peer's chain work is to download the headers and add it up. A fresh node
has nothing to compare against, so it must consider any offered chain, which is exactly the
situation an attacker can exploit by serving millions of cheap headers.

Core's answer is to download twice:

- **PRESYNC** — stream the whole chain, accumulate work, keep **one salted bit per 632 headers**
  (`HEADER_COMMITMENT_PERIOD`, `src/headerssync.cpp:16`), discard the headers themselves.
- **REDOWNLOAD** — once the accumulated work clears the threshold, fetch the chain again and check
  it against the stored commitments, so a peer cannot show a good chain in phase 1 and a cheap one
  in phase 2.

Presync is entered from `TryLowWorkHeadersSync` (`src/net_processing.cpp:2638`), which always has
the offered chain's fork point in hand as a `CBlockIndex*` (`chain_start_header`). **That matters
later: a presync chain always has a base we already accepted.**

---

## 2. What BNG's presync checks today

Per header, in `ValidateAndProcessSingleHeader` (`src/headerssync.cpp:178`):

1. `PermittedDifficultyTransition` on `nBits` (`src/headerssync.cpp:190`) — Core's coarse
   4×-per-boundary bound, unchanged.
2. A commitment bit every 632 headers (`src/headerssync.cpp:198`).
3. `m_current_chain_work += GetBlockProof(CBlockIndex(current))` (`src/headerssync.cpp:209`).

Before the batch ever reaches headerssync, `ProcessHeadersMessage` runs the tuple prefilter
(`src/net_processing.cpp:2856-2890`): `GetBranchPeriodWorkRequirementsForHeaderBatch`
(`src/pow.cpp:256`) tries to supply the active tip's trusted
`{nBits, nMajorWorkCtxSize, nMinorWorkRounds}`, and `CheckHeadersPoW`
(`src/net_processing.cpp:2486`) binds all three header fields to it when it can. When it cannot —
boundary-crossing batch, different period ancestor, min-difficulty network — it falls back to
`DeriveTarget(header.nBits, ...)`, i.e. "is this compact target well-formed at all".

For a presync chain the fallback is the normal case, because the batch's parent is not in the
block index after the first message. That is the design intent recorded in
[only-partial-anti-DoS.md](../spec/07-p2p-headers.md), not an oversight.

No CTA-SHA256 digest is computed during presync. That happens later, in
`ContextualCheckBlockHeader` → `CheckCtamProofOfWork` → `CtamMiningBackend::VerifyHeader`, for
headers that reach `AcceptBlockHeader`.

---

## 3. The gaps that are real

### 3.1 The memory dial is completely unchecked

`PermittedDifficultyTransition` (`src/pow.cpp`) bounds `nBits` only. Nothing in presync looks at
`nMajorWorkCtxSize`. A peer may assert any value in the `uint16_t` range, at any height, with any
step size, and presync will not notice.

This does not currently inflate anything, because of §6's `GetBlockProof` discussion. It becomes a
live inflation vector the moment that changes.

### 3.2 GIP-0003's own schedule rules are not applied

Two rules from [ChangeLog.md](../ChangeLog.md) §1.1–1.3 that presync does not enforce:

- during a `MEMORY` week `nBits` must **not** move at all (`GetNextWorkRequired`'s early return),
  yet `PermittedDifficultyTransition` allows the full 4× window at every boundary;
- `nMajorWorkCtxSize` moves only at a boundary, only in a `MEMORY` week, only by `{-1, 0, +1}`, and
  never below 27.

So presync accepts difficulty schedules that consensus will later reject outright. Every such
header is destined to fail `ContextualCheckBlockHeader`, but presync counts its work first.

### 3.3 Presync throws away the data needed to derive the real schedule

This is the part that decides how hard §3.2 is to fix, and it is the finding worth keeping.

To know what the requirement *should* be at a boundary you need three things:

| needed | why | does presync have it? |
|---|---|---|
| parent's median time past | selects `ENERGY` vs `MEMORY` week ([ChangeLog.md](../ChangeLog.md) §1.1) | **no** — needs the last 11 timestamps; only `m_last_header_received` is kept |
| first timestamp of the retarget window | the observed timespan, for both dials | **no** — headers are discarded |
| height | boundary detection | yes — `m_current_height`, counted from `chain_start` |

Both missing items are small, bounded, and cheap: an 11-entry timestamp ring for the median, and
one saved timestamp per retarget window. Neither is proportional to chain length. With them,
presync can compute the **exact** `WorkRequirements` for every height in the stream, starting from
a `chain_start` we already trust, and reject any header that deviates — strictly stronger than the
4× window, and with no CTAM involvement at all.

What that buys, stated honestly: it caps the work a fabricated chain may *claim* at the honest
schedule's rate, so claiming a lot of work requires claiming a long chain, which costs the attacker
bandwidth linearly. It is not a proof that any work was done. An attacker who follows the schedule
still fabricates headers for free.

### 3.4 No work is proved

The remaining gap after §3.1–3.3 is the real one: presync sums `GetBlockProof` over headers whose
CTA-SHA256 digest nobody computed. In Core the header's own SHA256d *is* the proof, so a header
that clears its target cost electricity to make, and the phase-1 accumulator is backed by
expenditure. In BNG the header's SHA256d is its identity, not its proof
([idenity-hash-vs-pow-hash.md](../spec/03-block-identity.md)), so the accumulator is an accounting
exercise until a digest is checked.

Scope of the damage: **bandwidth and commitment memory during IBD**. Nothing invalid enters the
block index — `ContextualCheckBlockHeader` still runs the full check on anything that reaches
`AcceptBlockHeader`. The gap is confined to the phase whose only job is to be cheap to reject.

---

## 4. What is *not* a gap

Earlier drafts of this analysis treated "verify the presync chain" as an unbuilt capability
requiring a second CTAM daemon, an instance manager and an admission policy. That was wrong, and
[fast-forward-vs-rewind-of-ctam-overlay.md](ctam-overlay-reachability.md) §8.2 already
says so. The relevant machinery exists and runs on every header BNG accepts:

- **Disposable branches, no commit.** `VerifyHeaderOnce` (`src/node/ctam_miner.cpp:423`) creates a
  branch, posts work to it, reads a verdict, deletes it. It explicitly never resizes or commits the
  trunk.
- **Genesis is directly reachable.** `parent_is_zero_state` (`src/node/ctam_miner.cpp:520`) maps
  height 0 to CTAM's zero state via a checkpoint-less `CreateBranch()`
  (`src/node/ctam_miner.cpp:566`).
- **Sequential replay of a header run.** `replay_known_lineage` (`src/node/ctam_miner.cpp:571`)
  walks a lineage and replays it forward onto one branch, chaining each step with `clone_from`.
- **Continuity across headers.** The `g_verification_branches` registry
  (`src/node/ctam_miner.cpp:99`), keyed by `(endpoint, parent hash)`, hands header *N+1* the branch
  left behind by header *N*, so an ordered run extends **one** lineage rather than replaying from
  scratch per header.

So "make a branch, feed it a sequence of headers, read the verdicts, throw it away" is an existing
operation. Wiring presync to it is orchestration on the BNG side, not new CTAM capability, and no
cost measurement gates the decision to try.

Two consequences worth stating plainly:

- The fresh-node case that presync exists to defend — IBD from genesis — is the *easy* case. The
  trunk sits at zero state, so the whole offered chain is forward-reachable
  ([fast-forward-vs-rewind-of-ctam-overlay.md](ctam-overlay-reachability.md) §8.3,
  first table row).
- Arguments of the form "2000 headers means 2000 round trips, therefore impossible" are not
  admissible here, per [CLAUDE.md](../../../../../CLAUDE.md), and the retained-lineage structure is
  the reason they are also probably wrong.

---

## 5. The constraints that actually shape a fix

These are structural, come from code, and are what a design has to work around.

### 5.1 A branch starts at the trunk's current state, never earlier

`CreateBranch(expected_trunk_height, expected_trunk_hash)` (`src/crypto/ctam_client.h:269`) takes a
precondition on where the trunk stands, not a target to seed from. A branch is a sparse overlay
whose reads fall back to the trunk, so it can extend forward arbitrarily far but cannot express a
state that existed *before* the trunk
([fast-forward-vs-rewind-of-ctam-overlay.md](ctam-overlay-reachability.md) §8.1).
Going backwards is the rewind journal, which is trunk mutation and out of bounds for verification.

For presync this is mostly benign — `chain_start` is in our index and, during IBD, at or ahead of
the trunk — but it is the reason presync verification of a chain forking *below* the trunk is not
simply "seed at that height".

### 5.2 A branch's context size is fixed when it is created

`replay_known_lineage` throws `"CTAM cannot rebuild a verification lineage across an uncommitted
context-size transition"` (`src/node/ctam_miner.cpp:588`) when a header's `nMajorWorkCtxSize`
differs from the branch's. The branch inherits `status.context_size` from the trunk at creation.

**This is the concrete blocker for presync verification, and it is not a cost question.** A presync
chain is long by definition and GIP-0003 moves the memory dial every other week, so any realistic
presync run crosses context-size transitions. A single branch cannot replay across one. A design
would need either a branch per context-size segment, or a CTAM-side capability that does not exist
today. Whichever it is, it should be settled before anything is written.

### 5.3 The trunk moves during IBD and clears the registry

`InvalidateCtamVerificationBranches` (`src/node/ctam_miner.h:80`) drops retained branches on trunk
movement, and `VerifyHeaderOnce` re-validates a retained entry against the observed trunk
checkpoint (`src/node/ctam_miner.cpp:475-489`) before reusing it. A presync lineage lives across
many messages and many minutes, so it must expect to be invalidated mid-run and to rebuild — and
rebuilding is exactly the O(chain) replay one is trying to avoid.

---

## 6. What the planned changes do to this picture

Each of these is on [TODO](../../../../../TODO). The first two have since landed; the rest have
not.

**`nHeight` in the header — landed** ([add-block-height-into-header.md](../spec/04-header-format.md)).
Helps modestly and in a bounded way. §5.2(a) makes intra-batch height consecutiveness a hard local
check; §5.2(b) lets the prefilter select a trusted tuple by *claimed* height when no parent is
known, with the standing rule that a failure there is *cannot tell* and must not call
`Misbehaving()`. §5.4 lists presync progress logging as in-bounds for a claimed height and
chainwork accounting as explicitly **out** of bounds. So height does not close §3.4 — presync
already tracks height by counting — but it widens where the tuple prefilter can apply at all.

**Rewind journal 16 → 288 — landed.** Irrelevant to presync directly (presync goes forward), but it
is what makes §5.1's "backwards is the journal" a usable statement for the reorg cases next door.
One measured consequence does touch presync's neighbourhood: the journal costs ~1.78 MiB of
retained overlay per entry, so a daemon at depth 288 sits at ~550 MiB rather than ~60 MiB
([add-block-height-into-header.md](../spec/04-header-format.md) §4.2.3). Nothing in presync
pays that — it neither commits nor rewinds — but it is the reason the functional suite pins
regtest daemons at 16.

**Full-chain verification as save → reset → replay → restore**
([fast-forward-vs-rewind-of-ctam-overlay.md](ctam-overlay-reachability.md) §8.7).
Adopted, and it removes the last argument for a second daemon. It is not a presync mechanism —
presync must keep the node operating — but it settles the "what about validating from zero"
question separately, which is why presync no longer needs to answer it.

**Bounded reset via periodic snapshots**
([add-block-height-into-header.md](../spec/04-header-format.md) §4.6). Recommended, not
committed. If CTAM ever retains a coarse full-state snapshot, §5.1 softens: a presync chain could
be verified from the nearest snapshot rather than from the trunk or from zero.

**`GetBlockProof` gains the memory factor.** This is the one that changes the risk, and it makes
§3.1 urgent. Today `GetBlockProof` (`src/chain.cpp:126`) is Core's `nBits`-only expression, so an
invented `nMajorWorkCtxSize` inflates nothing. Under the proposed `attempts << (ctx - 27)`
([fast-forward-vs-rewind-of-ctam-overlay.md](ctam-overlay-reachability.md) §7.1), each
`+1` of an entirely unchecked header field **doubles** that header's contribution to the
accumulator, up to a 36-bit shift at the proposed ceiling of 63. A presync chain that is already
free to fabricate would become free to fabricate at 2³⁶× the rate. **If that change lands before
presync enforces the memory schedule, presync gets materially worse, not merely no better.**

**Startup PoW recheck of the last N blocks.** Unrelated to presync, but it shares the retained
lineage and the "`BRANCH_STATE_MISMATCH` means cannot-tell, not invalid" taxonomy, so whatever
presync does with typed outcomes should match it.

---

## 7. Alignment with the ChangeLog

- [ChangeLog.md](../ChangeLog.md) §3 describes the header prefilter accurately and already scopes it:
  *"This is a prefilter, not a proof"*. Nothing in this document contradicts it.
- §10 "Deliberately not done" lists no consensus maximum for `nMajorWorkCtxSize`. §3.1 above is
  the presync-side face of that same open question: an unbounded field that nothing on the cheap
  path checks.
- **RESOLVED 2026-08-02, after this was written.** The tension below was real and has been settled
  **in favour of pricing both dials** ([`../spec/05-chainwork.md`](../spec/05-chainwork.md)). So the
  branch this document says presync's exposure depends on is the *worse* one: §3.1 is now a live
  inflation vector rather than a latent one, and §6's warning — *"if that change lands before presync
  enforces the memory schedule, presync gets materially worse, not merely no better"* — describes the
  current state of the tree. Tracked as [`../STATUS.md`](../STATUS.md) **P-02**. Original text:

- **One genuine tension to resolve, not resolved here.** §1.4 states that chainwork is `nBits`-only
  *by design* and that a per-block memory contribution to chain selection was **rejected**;
  [plan.md](../rationale/decisions.md) §5.2 records the same as decided on 2026-07-28. The
  [TODO](../../../../../TODO) item and
  [fast-forward-vs-rewind-of-ctam-overlay.md](ctam-overlay-reachability.md) §7 both
  treat pricing both dials as a change to be made. Those two positions cannot both stand. Presync's
  exposure depends entirely on which wins (see §6), so this should be settled before presync is
  designed — but it should be settled on its own merits in the chainwork discussion, not here.

---

## 8. Why this is scheduled last

Presync is the cheap-rejection path. Its design is a function of the consensus rules it is meant to
cheaply approximate, and those rules are still moving: the header format changes, the chainwork
formula may change, the rewind window changes, and the consensus rules themselves are being
restated from first principles (`doc/bng/consensus-rules.md`). Designing an approximation of a
moving target means rewriting it once per move.

So: **land the planned changes first, then review this document against the settled rules.** In
the meantime the position is the honest do-nothing — rely on `nMinimumChainWork`, the existing
bandwidth limits, and the fact that `ContextualCheckBlockHeader` still rejects everything invalid
before it reaches the index.

When the review happens, the questions to answer, in order:

1. Did `GetBlockProof` gain the memory factor? If yes, enforcing the memory schedule in presync
   (§3.2) is no longer optional and should land in the same change.
2. Fix §3.3 regardless — the timestamp ring and the window's first timestamp are small, need no
   CTAM, and turn a coarse 4× bound into an exact schedule check.
3. Only then decide on digest verification (§3.4), and decide it against §5.2: a single branch
   cannot cross a context-size transition, so the answer is a segmentation design or nothing.
4. Whatever is built must keep the typed-outcome discipline: a verification that cannot reach the
   needed state is *cannot tell*, never *invalid*, and never grounds for `Misbehaving()`.

---

## 9. Corrections this document makes to earlier text

Recorded so the older wording is not re-adopted by accident.

- [fast-forward-vs-rewind-of-ctam-overlay.md](ctam-overlay-reachability.md) §2.4 says
  the presync parent *"lives only inside `HeadersSyncState`, never in the block index"*. The
  chain's **start** is always a `CBlockIndex*` (`src/net_processing.cpp:2664`); it is the
  per-header parents after the first message that are absent. The distinction matters: the chain
  has a trusted base to replay from.
- The same section's framing invites the reading that presync verification needs new CTAM
  capability. It does not — §4 above, and §8.2 of that document.
- §6 OP1's option list presents a cost measurement as the gate on whether verification is possible.
  The real gate is §5.2, the context-size transition, which no measurement resolves.
