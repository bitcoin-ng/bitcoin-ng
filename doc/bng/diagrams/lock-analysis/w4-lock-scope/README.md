# W4, in pictures: why the verify round-trip sits under `cs_main`

This deck retells one open work item — `W4` in
[`open-work-items-post-reorg.md`](../../../gip/accepted/GIP-0003-dual-mining-difficulty/open-work-items-post-reorg.md#w4--the-round-trip-under-cs_main-mechanics-landed-decision-open)
— as a visual sequence, because the item is easy to misread as a performance
complaint and it is not one.

`W4` asks for a *decision*: whether BNG's CTAM proof check can be lifted out of
the `cs_main`-held path at all. The mechanics around it landed (connection reuse,
a per-call timeout, a five-way failure taxonomy). The verdict was never written
down. This deck exists to make the shape of that decision visible before anyone
writes it, and to separate three things that keep getting conflated: what the
lock actually protects, what the verify actually needs, and what was asserted
without measurement.

The arc: the asymmetry (1), the two stacks that produce it (2–3), why the lock is
there at all (4), what a verify really consumes (5), what re-couples it to the
lock anyway (6a–6b), the one invariant the lock genuinely buys (7), the split this
points at (8), and a recap of settled / open / never-true (9).

**Descriptive, not normative.** Where a flow is not implemented as the CTAM docs
describe it, the slide says so. Slide 6b flags one place where
[`lifestory/`](../../../../ctam/diagrams/lifestory/README.md) has gone stale against the code.

---

## 1 — The asymmetry

Start here, because everything else is an explanation of this one picture. Two
paths in the same subsystem, talking to the same daemon, with opposite lock
discipline.

Verifying a header is read-only. It forks a CTAM branch, hashes on it, discards
it; nothing shared is touched, and there is nothing to undo either way. That path
holds `cs_main` — Bitcoin Core's global chainstate lock — across every one of its
blocking REST round-trips.

Committing the trunk is the destructive operation. It moves the checkpoint and
**every other branch in the machine dies with it** — the next call against one
returns `409`, not `404`. That path holds `cs_main` for two instructions.

![The asymmetry](01-the-asymmetry.png)

<sub>[`01-the-asymmetry.d2`](01-the-asymmetry.d2) · [SVG](01-the-asymmetry.svg)</sub>

## 2 — The verify stack

`ProcessNewBlockHeaders` takes `LOCK(cs_main)` and holds it across the *entire*
headers batch, not per header. Inside that scope the call descends through
`AcceptBlockHeader` → `ContextualCheckBlockHeader` → `CheckCtamProofOfWork` →
`VerifyHeaderOnce`, and there it starts making blocking HTTP requests to a
separate process.

Two things are worth noticing. First, the round-trip count is not one — on the
off-tip path `replay_known_lineage` issues a `POST` and a `DELETE` per rebuilt
lineage block, so the number is unbounded. Second, the lock-free prefilter slot
that could do this work already exists: `HasValidProofOfWork` is called from
`net_processing.cpp:2850` before any lock is taken, and is deliberately stubbed
to pass an all-zeros digest, because it has no parent lineage to work with.

![The verify stack](02-verify-stack.png)

<sub>[`02-verify-stack.d2`](02-verify-stack.d2) · [SVG](02-verify-stack.svg)</sub>

## 3 — The mutation stack

Grep `ctam` across the whole of `validation.cpp` and there is exactly one
touchpoint: `CheckCtamProofOfWork`. `ConnectBlock`, `DisconnectBlock`,
`ConnectTip` and `DisconnectTip` contain none. `ConnectTip` only *queues* a
notification while holding `cs_main`.

Flow 4 — the trunk-moving one — runs later, on the validation-interface
background thread, with `cs_main` explicitly excluded. Its own comment
(`ctam_sync.cpp:500-503`) says that is precisely what makes calling blocking
REST from there safe. It crosses `cs_main` once at `:236`, for a reason slide 7
covers, and never holds it across a request.

![The mutation stack](03-mutation-stack.png)

<sub>[`03-mutation-stack.d2`](03-mutation-stack.d2) · [SVG](03-mutation-stack.svg)</sub>

## 4 — Why the lock is there: the CTAM call is a passenger

The lock is not held for CTAM's benefit. `ContextualCheckBlockHeader` is a
Bitcoin Core function whose contract begins `AssertLockHeld(::cs_main)`, because
the retarget math walks block ancestry: `GetNextWorkRequired(pindexPrev)`,
`GetNextCtamMajor(pindexPrev)`, `pindexPrev->GetMedianTimePast()`. Those are
cheap, bounded, in-memory reads of `m_block_index`, which is
`GUARDED_BY(cs_main)` — they genuinely need the map held still.

The CTAM round-trip was added inside that function. It inherited the lock by
position, not by requirement. That is the whole origin of `W4`.

![The passenger](04-the-passenger.png)

<sub>[`04-the-passenger.d2`](04-the-passenger.d2) · [SVG](04-the-passenger.svg)</sub>

## 5 — What a Flow 1 verify actually consumes

Two sources, and neither of them is the block index.

The header arrives off the wire and carries everything about its own claim:
`hashPrevBlock`, `nMajorWorkCtxSize`, `nBits`, and the work bytes. `GET /status`
supplies the daemon's own view: `bng_block_hash` and `context_size`. The
trunk-match test — *is the trunk parked on this header's parent?* — is a hash
comparison between a header field and a daemon response.

The ancestry that makes the hash context-sensitive is held **server-side**. That
is what the trunk checkpoint is for. BNG does not need to reconstruct lineage to
ask for a digest; it needs to name the base and let CTAM position itself.

![What verify needs](05-what-verify-needs.png)

<sub>[`05-what-verify-needs.d2`](05-what-verify-needs.d2) · [SVG](05-what-verify-needs.svg)</sub>

## 6a — What re-couples verify to the lock: the retained branch chain

If slide 5 were the whole story the hoist would be free. It is not, and this is
the first reason why.

`VerifyHeaderOnce` does not run stateless Flow 1. It posts with
`keep_branch: true` and caches the result in `g_verification_branches`, keyed by
parent hash, so header N+1 clones from header N's branch instead of rebuilding
from the trunk. That is a real optimisation — O(1) incremental hashing down a
batch — and it is exactly the state a trunk commit destroys.

A pure Flow 1 verify with `keep_branch: false` has nothing to lose to a commit.
The cache buys speed and pays in lock coupling. That trade is a choice, and
naming it is half of the `W4` verdict.

![The retained branch chain](06-what-recouples_1.png)

<sub>[`06-what-recouples_1.d2`](06-what-recouples_1.d2) · [SVG](06-what-recouples_1.svg)</sub>

## 6b — And the off-tip case: ancestry walks between round-trips

The second reason. When the header's parent is not the trunk tip,
`VerifyHeaderOnce` reaches into the block index for real:
`active_tip_index->GetAncestor(...)`, `LastCommonAncestor(...)`, and a
`walk = walk->pprev` loop inside `replay_known_lineage`. Those need `cs_main`,
and they are interleaved with one daemon round-trip per lineage block.

So one function, one lock scope and one name cover two jobs at different
altitudes: a stateless digest check that needs no chainstate, and a lineage
reconstruction that needs it throughout.

Note the doc drift this exposes: [`lifestory/`](../../../../ctam/diagrams/lifestory/README.md) slide 4a
still records Flow 2 as *"not implemented … no BNG caller uses them."* The code
disagrees.

![Off-tip ancestry walks](06-what-recouples_2.png)

<sub>[`06-what-recouples_2.d2`](06-what-recouples_2.d2) · [SVG](06-what-recouples_2.svg)</sub>

## 7 — The one invariant `cs_main` really does buy

This is the part that is easy to grep past, and it is the reason a hoist is not
simply free.

`CommitConnectedBlock` does not just avoid `cs_main` — at `ctam_sync.cpp:236` it
takes `cs_main` *specifically in order to acquire
`GetCtamVerificationGenerationMutex()` underneath it*, then releases `cs_main`
and keeps the generation mutex through the commit.

That makes `cs_main` a **gate** rather than the thing being protected. Because
`ProcessNewBlockHeaders` holds `cs_main` across a whole batch, the commit thread
cannot reach the generation mutex until that batch finishes — so a batch's
retained verification lineage cannot be cleared mid-run. The invariant is real
and load-bearing. Any hoist must either preserve it or give it up on purpose.

![The real invariant](07-the-real-invariant.png)

<sub>[`07-the-real-invariant.d2`](07-the-real-invariant.d2) · [SVG](07-the-real-invariant.svg)</sub>

## 8 — The split, and the precedent already in the tree

Put slides 5, 6 and 7 together and the decision stops being "hoist or don't." It
becomes a split along the line the code already draws between its two jobs.

Stateless Flow 1 goes in the prefilter slot that exists and is stubbed — header
bytes plus `GET /status`, `keep_branch: false`, no lock. The trunk-match test
doubles as a DoS gate: a header not building on the trunk tip is rejected without
a hash, which is the cheap pre-check BNG currently lacks.

The ancestry-dependent half snapshots what it needs under a brief `cs_main`,
releases, and replays lock-free. **That pattern is not hypothetical — the commit
path already does it**, at `ctam_sync.cpp:165` and `:190`:
`WITH_LOCK(::cs_main, return CollectHeadersAfter(base, target))`, then replay
against the daemon with nothing held. Applying it to the read-only path makes the
cheaper half consistent with the more dangerous half.

![The split](08-the-split.png)

<sub>[`08-the-split.d2`](08-the-split.d2) · [SVG](08-the-split.svg)</sub>

## 9 — Recap: settled, open, never true

The last slide separates the three categories that `W4` keeps collapsing.

**Settled** is the mechanics: connection reuse, the per-call timeout, the
five-way `CtamVerificationStatus` that distinguishes "invalid header" from "could
not evaluate," and the gate invariant from slide 7.

**Open** is the verdict itself, and it is three linked questions rather than one:
hoist stateless Flow 1 or not; keep the retained-branch cache or drop it; and
snapshot-then-replay Flow 2 or leave it fully locked.

**Never established** is the claim that started the whole thread — that this
round-trip causes observable RPC contention. It was asserted without measurement
and has since been retracted; one group-3 test passes at low parallelism. So this
is a decision about shape and consistency, not a fix for a measured bug.

The reason to record it anyway is slide 1. The asymmetry is hard to defend on its
face even with no measurement at all, and while it stays unrecorded it keeps
getting rediscovered as a suspected bug — which is how `W4` started.

![Recap](09-recap.png)

<sub>[`09-recap.d2`](09-recap.d2) · [SVG](09-recap.svg)</sub>

---

## Regenerating the diagrams

The `.d2` files are the only hand-edited source. The `.svg` and `.png` are build
artifacts, but they are committed so the diagrams render in plain Markdown
viewers without the D2 toolchain installed.

```sh
./build.sh
```

That delegates to [`doc/ctam/diagrams/build-d2.sh`](../../../../ctam/diagrams/build-d2.sh),
the shared rendering implementation behind every diagram folder in the tree. This
deck lives under `doc/bng/` but still uses that script — there is one
implementation, not a copy per folder. It needs `d2`
(`brew install d2`) to compile `.d2` → `.svg`, falling back to the
`terrastruct/d2:latest` container if no local `d2` is on `PATH`:

```sh
docker run --rm -v "$PWD:/work" -w /work terrastruct/d2:latest d2 in.d2 out.svg
```

and `rsvg-convert` (`brew install librsvg`) to rasterize `.svg` → `.png`. There
is no container fallback for the PNG step; without librsvg the SVGs are still
written and the script names the stale PNGs.

**A `.d2` change without its regenerated `.svg`/`.png` twin is an incomplete
change.** Each file declares its own classes rather than importing a shared
palette, so every diagram is readable standalone.

## Related documentation

- [`open-work-items-post-reorg.md`](../../../gip/accepted/GIP-0003-dual-mining-difficulty/open-work-items-post-reorg.md)
  — the source document, `W4` in particular
- [`HasValidProofOfWork-vs-ContextualCheckBlockHeader.md`](../../../gip/accepted/GIP-0003-dual-mining-difficulty/HasValidProofOfWork-vs-ContextualCheckBlockHeader.md)
  — where `W4` asks for the verdict to be recorded; it is not there yet
- [`ContextualCheckBlockHeader.md`](../../../gip/accepted/GIP-0003-dual-mining-difficulty/ContextualCheckBlockHeader.md)
  — §"CTAM proof validation is a separate check", which contemplates moving the
  cryptographic check to `CheckBlockHeader()`
- [`lifecycle.md`](../../../../ctam/diagrams/lifecycle.md) — the flows this deck refers to by number
- [`lifestory/README.md`](../../../../ctam/diagrams/lifestory/README.md) — the same flows as a deck; see
  slide 6b for where it has drifted from the code
- [`ctam-branches-vs-trunk.md`](../../../../ctam/ctam-branches-vs-trunk.md) — the branch /
  trunk model, and why a commit's blast radius is correct rather than a limitation
- [`integration.md`](../../../../ctam/integration.md) — which flows the C++ client performs
  today
