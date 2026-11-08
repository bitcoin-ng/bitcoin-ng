# Reconcile, then recheck: BNG startup in pictures

This deck retells [`../README.md`](../README.md) — the startup-order analysis of
2026-08-02 — as a visual sequence. It exists because the two operations it
covers look redundant and are not, and because one of the reasons written down
for the current ordering turned out to be wrong.

The question behind it: BNG deleted Core's stateless `CheckProofOfWork` from the
block-index load, because BNG's proof is CTAM-state-sensitive and cannot be
checked from a header alone. Where does the replacement go, and why does the
node hash the same headers twice at boot?

The arc: the timeline (1), why the check cannot sit where Core's did (2), what
the reconcile really does (3), why the recheck follows it (4), why a replay is
not a proof check (5), why on a normal restart the replay does not even happen
(6), what the recheck actually verifies (7), and a recap of settled / corrected
/ open (8).

**Descriptive, not normative.** Every claim here is a line reference in the code
as of this branch. Slide 8 marks the one thing that is an idea rather than a
decision, and slide 2 marks a doc comment that contradicts the code.

---

## 1 — One function, one order

Start with the geography, because "before `AppInitMain`" versus "inside
`AppInitMain`" is a distinction none of this turns on. The leveldb iteration
that loads the block index, the reconcile, and the recheck are all inside that
one function; what separates them is Step 7 versus Step 12.

Two things are worth marking on the way past. `CtamMiningBackend` is constructed
at `init.cpp:1309` — early, in Step 7, before the index is even read. And the
red dashed box is where Bitcoin Core checks proof-of-work and BNG does not.

![The startup timeline](01-the-timeline.png)

## 2 — Why the check cannot sit where Core's did

The obvious question is why the replacement did not simply stay in the leveldb
iteration. The documented answer — "there is no tip and no CTAM backend at that
point" — is half wrong: the backend is constructed before `LoadChainstate` runs,
and the CTAM daemon is a hard prerequisite that is already up.

The three real blockers are more informative. Two of them are about the block
index not being finished: there is no tip yet, and `pprev` / `nHeight` are
assigned by a sort pass *after* the iteration, so there is no parent from which
to derive a work requirement. The third is the one that shapes the rest of the
deck — CTAM's trunk has not been reconciled with anything, so at that moment the
daemon may still be sitting on a branch this node has abandoned.

![The three real blockers](02-not-in-the-iteration.png)

## 3 — What the reconcile is

`EnsureCtamAlignedTo` is a boot-time handshake between the daemon's *persisted*
trunk and this node's chain, and its direction of authority is the thing to hold
on to: the block index on disk is authoritative, and CTAM is rebuilt to agree
with it. CTAM is a derived cache, never the source of truth.

Three paths. The clean-shutdown path compares one `/status` response against the
tip and returns, having replayed nothing. The divergent path rewinds to the last
common ancestor through the journal and replays the suffix. The fallback resets
and replays from genesis. Whichever path runs, the trunk afterwards sits at the
active tip by construction — which is exactly what slide 4 needs.

![The reconcile's three paths](03-what-reconcile-does.png)

## 4 — Why the recheck runs after it

With the trunk at the tip, re-verifying a recent block is a *rewind* — down to
that block's parent, in the direction the 288-entry journal and
`rewind_usable_depth` exist to serve. A negative result then means one thing:
the header is bad.

Run the recheck first and the trunk sits wherever it happened to persist.
Verifying a block becomes a forward replay from an unaudited state, and a
negative result no longer distinguishes a bad header from a stale trunk. That
distinction is the only thing the check is for, so the wrong order does not make
it weaker — it makes it useless.

![Ordering: rewind from an aligned trunk versus replay from an unknown one](04-ordering.png)

## 5 — A replay is not a proof check

Here is where the "isn't this all double work?" objection lands. The reconcile's
replay does push every header through CTA-SHA256, so it certainly *computes*
hashes. It just never checks one.

`ReplayAndCommitRun` receives a digest per step and inspects only whether the
branch was retained; `DigestMeetsTarget` appears nowhere on that path, though it
is right there on the mining path at `ctam_miner.cpp:355`. Worse for the
objection, the replay takes its difficulty straight off the header being
replayed — so a chain of headers all claiming an easy `nBits` replays exactly as
cleanly as the honest one. The recheck recomputes the required triple from the
retarget rule instead. Different question, not a repeat.

![Replay versus recheck, step by step](05-replay-is-not-a-check.png)

## 6 — And usually the replay does not run at all

The objection has a second problem, independent of the first. It pictures the
genesis reset-and-replay, which is the fallback path. On a clean restart the
reconcile compares one `/status` response, finds the trunk already at the tip,
and returns — zero headers replayed, zero hashes computed.

![What the reconcile actually executes on a normal boot](06-the-common-case.png)

## 7 — What the recheck actually does

The mechanics, in the order they happen. One `/status` read *before* `cs_main`
is taken, to learn how far back the daemon can rewind and bound the depth to it;
then the lock, held across the whole batch, because a trunk commit between two
headers would clear CTAM's branch registry mid-run. Blocks are walked
oldest-first so each header's verification branch becomes the next one's clone
source — one branch extended *N* times, not *N* replays of the ancestry.

Three outcomes, and the middle one is the reason slide 4's ordering matters:
*cannot tell* must stay distinguishable from *corrupt*. Only `INVALID` aborts
startup.

![The recheck pipeline and its three outcomes](07-the-recheck.png)

## 8 — Recap

What is settled, what the docs get wrong and where, and the one idea this
analysis surfaced without deciding.

![Recap](08-recap.png)

---

## Regenerating

```sh
./build.sh
```

The script delegates to [`build-d2.sh`](../../../ctam/diagrams/build-d2.sh),
which needs `d2` (`brew install d2`, or the `terrastruct/d2:latest` container as
a fallback) and `rsvg-convert` (`brew install librsvg`) to rasterize `.svg` →
`.png`. There is no container fallback for the PNG step; without librsvg the
SVGs are still written and the script names the stale PNGs.

**A `.d2` change without its regenerated `.svg`/`.png` twin is an incomplete
change.** Each file declares its own classes rather than importing a shared
palette, so every diagram is readable standalone.

## Related documentation

- [`../README.md`](../README.md) — the source document, with every line reference
- [`ChangeLog.md`](../../../gip/archived/GIP-0003-dual-mining-difficulty/ChangeLog.md)
  — §2.5, the paragraphs this analysis started from; §4.4 for the init sequence
- [`persistence-n-reconciliation.md`](../../../gip/archived/GIP-0003-dual-mining-difficulty/architecture/13-startup-and-persistence.md)
  — Contract #1, CTAM as a derived cache; slide 3's direction of authority
- [`reorg-n-ctam-orchestration.md`](../../../gip/archived/GIP-0003-dual-mining-difficulty/architecture/12-orchestration.md)
  — why the reconcile must not be called with `cs_main` held
- [`unified-pow-check.md`](../../../gip/archived/GIP-0003-dual-mining-difficulty/spec/02-work-requirements.md)
  — §6.1, why the work requirement is not a function of height (slide 2, blocker 2)
- [`harden-ctam-mining.md`](../../../gip/archived/GIP-0003-dual-mining-difficulty/rationale/2026-07-19-ctam-mandatory.md)
  — CTAM as a mandatory dependency on every path
- [`lock-analysis/w4-lock-scope/`](../../lock-analysis/w4-lock-scope/README.md)
  — the companion deck on `cs_main` around CTAM round-trips (slide 7's lock)
- [`consensus-rules.md`](../../../consensus-rules.md) — the normative rules
