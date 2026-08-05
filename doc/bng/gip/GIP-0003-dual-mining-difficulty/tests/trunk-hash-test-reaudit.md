# Re-auditing the functional suite against `trunk_hash`

**Companion to [`functional-suite-tracker.md`](functional-suite-tracker.md).** The tracker records
*what failed and what was done about it*. This document argues that a specific class of those
conclusions was **unfalsifiable when it was reached**, says why, and gives the procedure for
re-deriving them now that CTAM 0.7.0 makes the missing observation possible.

It is not a claim that the tracker is wrong. It is a claim that for one class of test — anything
involving a restart, a reindex, a rewind, or a fork — the evidence available at triage time could
not distinguish "the test is stale" from "the node put CTAM in the wrong state", and that both
verdicts were nonetheless recorded with the same confidence.

---

## 1. The gap, stated precisely

A BNG block id is a CTA-SHA256 digest **against its parent's trunk state**. The digest alone is
therefore not a meaningful value; `(trunk state, digest)` is. Until CTAM 0.7.0, BNG had no name for
the first half of that pair.

What it had instead:

| Question | What the old code could ask | Why that is not an answer |
|---|---|---|
| Which trunk state is CTAM in? | `bng_height` / `bng_block_hash` from `/status` | Metadata **BNG itself supplied** at commit time and CTAM echoed back. It is an assertion the node made about itself, not an observation of the engine. |
| Is CTAM at the initial state? | `trunk_key == 0 && !bng_height && !bng_block_hash` | `trunk_key == 0` meant *could not determine* in three separate load arms. A machine with real history could present exactly this shape. |
| Is this branch still valid? | `parent_key == trunk_key`, plus height and hash | Branch keys restart at `1` after every commit. The three-term match existed because no single term was an identity. |
| Did a restart come back to the same state? | it did not ask | — |
| Was this digest computed against the state I think it was? | it could not ask | — |

The last two rows are the whole problem. **A test could observe that a digest was wrong, but never
that the state it was taken against was wrong** — so every such failure arrived as "the hash does
not match", and the triage step that follows is guesswork dressed as analysis.

### 1.1 The clearest instance, already in the tracker

Category **S** (`wallet_basic`, STATUS **O-09**) reads, in part:

> On the third restart the rewind returned a *confident wrong answer* instead: a digest that misses
> the target, reported as corruption. […] it is the digest that is wrong, i.e. **the replay ran
> against the wrong parent state.**

That last clause is the correct diagnosis, and it was reached by *elimination* — the header check
passed, so it must be the state. It could not be reached by *observation*, because there was
nothing to observe. With `trunk_hash`, "the replay ran against the wrong parent state" becomes a
one-line assertion at the point of failure rather than an inference three steps removed from it.

Category **I** ("a chain that forks at genesis can never be verified", 13 tests) is the same
shortfall in its other form: the landing state exists physically but has no name, so nothing can
ask for it. §1.1 of [`../spec/08-genesis-and-height-zero.md`](../spec/08-genesis-and-height-zero.md)
works through what 0.7.0 does and does not fix there — the short version is that S0 now has a name
and S1 still does not exist.

### 1.2 Why this makes a whole class of verdicts suspect

When a test fails and the only observable is a mismatched digest, there are two available stories:

1. **the fixture is stale** — the test hard-codes an id from before some change; or
2. **the node drove CTAM into a state it should not have** — the id is freshly derived and wrong.

These produce *identical symptoms*. Story 1 is cheaper to act on, always available, and — because
the header-format and block-id changes really did invalidate a great many fixtures — usually true.
That combination is exactly the setup for systematically over-applying it.

**So the suspect set is not "tests that failed". It is "tests where story 1 was applied and the
test then passed."** A passing test is not evidence the diagnosis was right: regenerating a fixture
from a running node makes the test agree with the node **whatever state the node was in**. If the
node was wrong, the regenerated fixture records the wrong answer and the test now defends it.

That is the specific failure mode this document exists to find, and it is why "it passes now" is
not an acceptable response to any row below.

**A worked example, produced while writing this document.** The C++ `/status` fixtures were
migrated to `trunk_hash` by replacing every `"trunk_key":0` with S0. That is wrong for the fixtures
modelling a trunk committed at height *N*: a real CTAM server never reports S0 with a checkpoint
set, because every commit moves the identity off it. The fixtures therefore asserted a state no
server can be in — and because they were *fixtures*, nothing objected. Six tests failed, which is
the good outcome; had the substitution happened to satisfy the predicates, the suite would have
gone green while pinning an impossible state as the expected one.

Two things to take from it. First, the category is not hypothetical, and it is easy to produce
while actively trying to avoid it. Second, **the check that caught it was a test asserting
behaviour, not a test asserting a value** — which is the argument for §5 landing before §3.

---

## 2. What `trunk_hash` makes assertable

Six new assertions, none of which was expressible before. Everything in §3 and §4 is built from
these.

| # | Assertion | Written as |
|---|---|---|
| **T1** | This node's CTAM server is at the initial state | `trunk_hash == compute_ctam_s0(ctx_size, blob_sha, seed_empty)` |
| **T2** | This node's CTAM server is configured for **this network** | the same comparison — the blob digest and fill flag are S0 inputs, so a mismatched seed fails T1 |
| **T3** | The trunk did not move across this operation | `trunk_hash` before `==` after |
| **T4** | The trunk moved exactly *n* times | count of distinct `trunk_hash` values observed, `== n + 1` |
| **T5** | A restart came back to the same state | `trunk_hash` before shutdown `==` after startup |
| **T6** | A **rewind** to height *N* landed where it did last time | `trunk_hash` at *N* now `==` `trunk_hash` recorded at *N* earlier — **rewind only**, see §2.1 |

T5 and T6 are the two the suite has never had. Note what T4 gives that a commit *count* does not:
it is derived from the engine's own reported values, so a commit that happened without the node
intending it is visible, whereas a counter the node increments itself is not.

**One limit, stated up front so nothing is built on the stronger reading.** `trunk_hash == S0`
means *no commits since the last reset*, not *no commits ever*; a reset at the same `context_size`
reproduces the same S0. T1 is a statement about **state**, never about **history**. A test that
wants "this node has never mined" must get that from somewhere else.

### 2.1 T6 does not survive a change of commit cadence — measured

**An earlier draft of this document was wrong about T6, and the correction matters more than the
original claim.** It named "compare per-height `trunk_hash` across a reindex" as the highest-value
experiment in the whole re-audit. That experiment was run
([`ctam_reindex_state_identity.py`](../../../../../test/functional/ctam_reindex_state_identity.py))
and the hashes differ — but **not because the rebuild is wrong**.

`trunk_hash` chains **one link per commit**, over a digest of the delta that commit applied
(CTAM-0008 §2). A normal sync commits once per block through `CommitConnectedBlock`. A rebuild
batches: the node's own log for a 30-block chain reads

> `Rebuilt 30 block id(s) on a CTAM overlay branch in 8 trunk commit(s)`

Thirty single-block commits and eight batched commits are two different mutation histories that
leave byte-identical trunks and identical block ids. Producing different identities for them is
exactly what a chained delta hash is *for* — it is the property CTAM-0008 §2 chose it over a state
hash to get.

**So T6 is a rewind property, not a replay property.** A pure pop restores the recorded hash
because it undoes the same operands in reverse; CTAM asserts this itself in
`rewind_restores_the_recorded_trunk_hash`. Anything that re-derives a chain with a different commit
cadence is outside its reach.

**This qualifies a claim made upstream.** CTAM-0008 lists *"cross-node agreement: two CTAM
instances that replayed the same chain must report the same `trunk_hash`"*. That holds only when
both replayed with the **same commit cadence**. A reindexed node and a normally-synced node hold
the same chain, the same ids and the same trunk bits, and report different `trunk_hash`. **BNG must
never compare `trunk_hash` across nodes, or against a value recorded before a reindex, to decide
whether two nodes agree.** `(height, block_hash)` remains the only cross-node identity — which is
what [`../../../../ctam/state-algebra.md`](../../../../ctam/state-algebra.md) §6 already says, and
this is a second, independent reason for it.

---

## 3. The re-audit, by category

Priority order. Each row says what to assert, and what result would mean the recorded verdict was
wrong.

### 3.1 Priority 1 — restart and reindex (T5)

Highest priority because category **S** is standing proof that at least one real node bug lives
here, and because a rebuild that is self-consistent but wrong would be invisible to every test in
this group as currently written.

| Tests | Recorded as | Re-audit |
|---|---|---|
| `wallet_basic` | **S**, open, node bug O-09 | Record `trunk_hash` at every restart boundary and after the reindex. **T5** should hold across a clean restart and does not have to hold across the reindex. The specific question: at the third restart, is the trunk at the hash it held at height 217 the *first* time, or a different one? If different, the rebuild produced a different state for the same chain — a much stronger and more specific bug than "corruption". |
| `feature_reindex_init`, `feature_reindex_readonly`, `wallet_reindex`, `feature_presegwit_node_upgrade`, `feature_reindex` (4 cases + `out_of_order`), `feature_coinstatsindex` ×2 | **G**, fixed by `CtamChainRebuild` | **The gap is real and `trunk_hash` does not close it — see §2.1.** These pass because the rebuild produces ids the node accepts; whether it produces *the same trunk state* as the original sync is still unverified. The obvious check (compare per-height `trunk_hash`) was tried and does not work: the rebuild batches its commits, so the identity legitimately differs. What **is** now pinned, by [`ctam_reindex_state_identity.py`](../../../../../test/functional/ctam_reindex_state_identity.py), is that every **block id** survives a reindex unchanged, plus the cadence difference itself. Closing the remaining gap needs something that does not exist: a digest of the trunk bits, which CTAM declines to expose on cost grounds. |
| `ctam_restart_coordination.py` | passes | It is the dedicated test for this property and it currently cannot state the property. Add T5 and T6 here first — it is the cheapest place to find the bug if there is one. |
| `feature_framework_startup_failures`, `feature_blocksdir`, `feature_config_args`, `feature_init` | assert on an init error, get the CTAM alignment one | Unaffected by `trunk_hash` as such — but the alignment error they collide with is produced by the code §4 of the adoption plan rewrites, so re-read the expected strings after that lands. |

### 3.2 Priority 2 — fixtures regenerated from a running node (§1.2)

Every fix in the tracker's "Fixes landed" table whose method was *read the value from the node and
bake it in*. Each one is only as correct as the node's state at the moment it was read.

| # | Fix | Re-derive by |
|---|---|---|
| 15 | genesis id read from the node (`interface_rpc`) | assert **T1** first, then read. On a fresh datadir this is nearly certainly fine — but "nearly certainly" is what the assertion replaces. |
| 21 | `rpc_dumptxoutset` base hash + snapshot sha256 | the tracker says "verified reproducible first", which is the right instinct and is *not* the same as verified-correct: reproducible-from-a-wrong-state is still reproducible. Add T1/T3 around the generation. |
| 22 | genesis id in `wallet_importdescriptors` rescan log | same as 15 |
| 23 | `rpc_blockchain` header comparison | compares served bytes rather than a recomputed digest — structurally sound, lowest risk in this group |
| 24 | fast-forward chain dump regenerated | regenerated **on demand when the file is absent**, so it re-bakes whatever state the node is in at that moment, silently, on any machine. Gate the regeneration on T1. |
| 25 | `rpc_getblockstats` fixture chain rebuilt | the largest regenerated fixture in the suite (294-line JSON). Gate its `--gen-test-data` path on T1 and record the per-height `trunk_hash` sequence alongside it, so a later regeneration is comparable to this one. |
| 19 | 17 `bitcoin-tx` fixtures re-encoded | address encoding only, no CTAM involvement — **excluded**, no re-audit needed |
| 16, 17 | HRP and versionbits constants | chainparams facts, not state-derived — **excluded** |

The pattern to install, once, in the framework: **a fixture-regeneration helper that refuses to run
unless T1 holds.** That converts this whole category from "audit each one" to "cannot recur".

### 3.3 Priority 3 — the fork-at-genesis cluster (category I, 13 tests)

`feature_abortnode`, `rpc_preciousblock`, `p2p_unrequested_blocks`, `rpc_getchaintips`,
`rpc_generate`, `rpc_txoutproof`, `p2p_ibd_stalling` ×2, `p2p_invalid_block` ×2, `p2p_v2_transport`,
`rpc_getblockfilter`, `rpc_invalidateblock`, `wallet_orphanedreward`.

**Do not expect 0.7.0 to fix these.** S1 does not exist until genesis is committed
([`../spec/08-genesis-and-height-zero.md` §7](../spec/08-genesis-and-height-zero.md#7-the-fix-commit-genesis)),
and that is a separate change with a chain rebuild attached. What 0.7.0 changes here is only the
diagnosis: the tracker notes at §6.5 of the genesis document that these 13 arrive under **five
different error vocabularies** from three components, and that only the Python one names the actual
condition. With T1 available, a test can state "the trunk is at S0 and the header's parent is
genesis" directly, so the five vocabularies collapse to one observable precondition.

Concrete action: add that precondition assertion to `ctam_block_solver.py`'s existing
`common["height"] == 0` raise site (tracker category I, genesis document §5 site 12) so the message
distinguishes *the trunk is at S0 and cannot go back further* from *the trunk moved past genesis
and cannot return*. Those are different bugs and currently share a message.

### 3.4 Priority 4 — cost failures (C′)

`feature_signet`, `feature_assumevalid`, `feature_reindex`'s `continue_reindex_after_shutdown`,
`feature_coinstatsindex`'s reorg case.

Unaffected by `trunk_hash` — these are wall-clock, not correctness. Listed only so they are not
re-triaged under this effort. Per [`CLAUDE.md`](../../../../../CLAUDE.md), any claim that one of these
is *inherently* too expensive needs a benchmark, and none has one.

### 3.5 Excluded, with reasons

So the scope is bounded and nobody re-derives it: category **A** (SHA256d ids — a Python-side
computation, no trunk state involved), **D** (`nHeight` on hand-built blocks), **E**/**M** (runner
plumbing), **F** (logging), **P** (threading), **R** (address encoding), **Q** (chainparams
constants). None of these reads or depends on trunk state.

---

## 4. Two structural findings, independent of any individual test

### 4.1 There is no blacklist

The tracker's "open" rows are **markdown, not machinery**. `test_runner.py` has no exclusion list;
`SkipTest` is raised for missing modules and for an unavailable CTAM server, never for a known
failure. So "blacklisted" describes a state of the document, not a state of the suite: a full run
still runs every one of them and still fails.

That is defensible — better than silently skipping — but it has two consequences worth naming:

- **Nothing detects a known-failing test that starts passing.** A fix elsewhere that repairs one of
  the 13 category-I tests produces no signal at all.
- **Nothing prevents a known-failing test from being "fixed" by regenerating its fixture.** §1.2 is
  not a hypothetical risk; it is the path of least resistance every time one of these is revisited.

Recommendation: an `known_failures.py` mapping test → tracker category, consulted by the runner to
report `EXPECTED FAIL` and — crucially — **`UNEXPECTED PASS`**. Small, and it turns the tracker
from a document into a check.

### 4.2 The suite asserts on digests, never on states

Across the whole functional framework there is currently **no assertion of the form "CTAM is in
state X"** — because until 0.7.0 there was no X to name. Every CTAM-related assertion is either
about a digest, a height, or an error string.

That is the root of §1.2: with only digests observable, a stale fixture and a wrong node state are
the same event. The framework work in §5 is what changes it, and it should land before the
individual re-audits, not alongside them — a re-audit performed without T1–T6 available reproduces
exactly the triage that is being re-audited.

---

## 5. Framework work, in order

Each item is small; the ordering matters more than the size.

1. **`compute_ctam_s0()` in `test_framework/`.** ✅ **Landed** as
   [`test/functional/test_framework/ctam_trunk_identity.py`](../../../../../test/functional/test_framework/ctam_trunk_identity.py),
   mirroring `ComputeCtamS0` from [`../spec/09-trunk-hash-adoption.md` §3](../spec/09-trunk-hash-adoption.md).
   The two cross-repo fixed vectors from CTAM-0008 §9 run **on import**, so a drift is a loud
   failure at the top of a test run rather than a puzzling mismatch deep inside one — a Python
   helper that disagrees with the C++ one is worse than no helper.
2. **`ctam_trunk_hash()` and `assert_ctam_initial_state()`.** ✅ **Landed** on
   `BitcoinTestFramework` (T1 and the raw value, plus `ctam_status()`).
3. **A version gate in the harness.** ✅ **Landed** in
   [`test/ctam/ctam_server_bootstrap.py`](../../../../../test/ctam/ctam_server_bootstrap.py):
   a pre-0.7.0 server is refused in those words. Without it the first symptom is a `KeyError` on
   `trunk_hash` deep inside a test, which reads as a framework bug rather than as "you are running
   a stale CTAM binary" — and `cargo build` reuses whatever is in `target/release`, so a stale
   binary is the easy mistake here.
4. **`ctam_block_solver.py` records `(height, trunk_hash)` as it mines.** Partially done: the
   solver's trunk-invalidation tuple now keys on `trunk_hash`, but it does not yet *retain* the
   per-height sequence. That retention is what makes **T6** possible at all, and it costs one
   `/status` read per commit on a path already making several.
5. **Regeneration guard.** Any fixture-generating path (`--gen-test-data`, the fast-forward dump)
   asserts T1 before writing. §3.2. **Not done** — this is the one that converts §3.2 from "audit
   each one" into "cannot recur", so it is the highest-value item remaining here.
6. **Then, and only then, the re-audits in §3**, in priority order.

Steps 1–5 are the deliverable; 1–3 are done. Step 6 is open-ended by nature and should be run as a
loop against the tracker, appending to it rather than to this file.

---

## 6. What would falsify this document

Stated so it is checkable rather than merely persuasive:

- ~~If §3.1's T6 comparison across a reindex holds for every height, `CtamChainRebuild` is
  state-identical and the largest suspicion here is retired.~~ **Run, and the premise was wrong**
  — §2.1. The comparison cannot work, because a rebuild batches its commits and `trunk_hash`
  chains per commit. The suspicion is neither confirmed nor retired: it is **not currently
  checkable by any available observation**, which is a more useful thing to know than either
  answer would have been. Whether that gap is worth closing — and it would need a trunk-bits
  digest CTAM deliberately does not expose — is now the open question.
- If category **S**'s third restart shows a `trunk_hash` matching the recorded one for height 217,
  then the wrong-parent-state hypothesis in O-09 is wrong and the bug is elsewhere.
- If the seed-blob digest pinned in `chainparams` (adoption plan §3.2) turns out to differ from
  what the test CTAM servers report, then every id in the suite was derived against a blob nobody
  had checked, and the scope of this re-audit is larger than §3 describes.

---

## 7. Relationship to the tracker

- **The tracker stays the record of runs, failures and fixes.** New findings go there, under their
  existing categories, with a note that the verdict was re-derived under T1–T6.
- **This document is the method, and it is finite.** When §5 is done and §3 has been walked once,
  it stops being a plan and becomes history; fold its conclusions into the tracker and delete it.
- **Neither file carries checkboxes.** Per [`../STATUS.md`](../STATUS.md), that file is the only
  tracker; open items from here get `T` (tests & harness) ids there.
