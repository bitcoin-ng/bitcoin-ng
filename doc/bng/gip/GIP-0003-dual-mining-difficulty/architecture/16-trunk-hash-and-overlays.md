# 16 — `trunk_hash` dynamics when one overlay is hashed more than once

**Architecture.** What happens to the trunk's identity when several CTA-SHA256 computations run on
a single trunk overlay before it is committed, versus one commit per computation. The two produce
**identical block ids and identical trunk bits**, and **different `trunk_hash`**. That is not a
defect in the identity; it follows from what the identity is. It *was* a defect in BNG's
fast-forward, which used the batched cadence and so produced an identity no other node could
reproduce. §6 records the fix — fast-forward now commits at the same cadence as the live tip — and
§7 what it took.

Vocabulary and the overlay lifecycle: [`10-trunk-and-branches.md`](10-trunk-and-branches.md).
Who may write to the trunk: [`11-write-discipline.md`](11-write-discipline.md). The rebuild that
derives ids rather than consuming them: [`15-chain-rebuild.md`](15-chain-rebuild.md). How BNG
adopted the value: [`../spec/09-trunk-hash-adoption.md`](../spec/09-trunk-hash-adoption.md). The
qualification this supersedes: [`../../../../ctam/state-algebra.md`](../../../../ctam/state-algebra.md) §6.

---

## 1. A commit is three things at once

`Machine::commit_branch_with_bng_metadata` (`ctam/src/state/machine.rs`) applies an overlay to the
trunk in one step with three separable effects:

1. **Bits.** `trunk.xor_from_branch(&branch)` flips every trunk bit the overlay holds an entry for.
   Presence is the flip; the entry's stored value is not read.
2. **Seed.** `trunk.prev_ctx_seed` takes the overlay's `last_ctx_seed`, masked to the overlay's
   context size.
3. **Identity.** `trunk_hash = trunk_hash_next(prev_trunk_hash, branch_digest(branch, transitions),
   checkpoint, context_size)` — one link, chained from the previous identity, over a digest of
   *this overlay*.

Then `branches.clear()`: every other overlay in the registry dies, because a commit moved the base
they were interpreted against.

`branch_digest` (`ctam/src/state/identity.rs`) covers the overlay's `(index, value)` entries sorted
by index, the overlay's `context_size`, its `last_ctx_seed`, and any resize transitions the commit
consumes. It deliberately excludes `key`, `parent`, `name`, `orphaned`, `cxor_count` and `rewind`.
**`cxor_count` never reaches the identity** — it is backing-drift bookkeeping, and a clone carries
it for that reason alone.

## 2. Repeated hashing on one overlay is exact

Hold one overlay across N headers, chaining with `clone_from` and deleting the predecessor, and the
digests are **bit-identical** to hashing each header against a trunk that committed the one before
it. Three properties in `ctam/src/state/branch.rs` make that true, and all three are needed:

- **`get_bit` reads overlay-then-trunk.** The effective state at step *k* is the base trunk overlaid
  with everything steps 1..*k* changed — exactly the trunk a per-block commit regime would be
  sitting on.
- **`set_bit` stores only differences, and removes an entry that returns to the trunk value.** So the
  accumulation is a true XOR-composition, not a log. A bit flipped at block 2 and flipped back at
  block 7 leaves **no** entry behind.
- **`cxor` seeds from `self.last_ctx_seed.unwrap_or(trunk.prev_ctx_seed)`.** The sliding window
  chains inside the overlay exactly as it would chain through the trunk via effect 2 above.

Consequence: the final trunk bits are the same under either cadence, and every intermediate digest —
every block id — is the same. This is not a hypothesis;
[`../../../../../test/functional/ctam_chained_trunk_hash.py`](../../../../../test/functional/ctam_chained_trunk_hash.py)
case 7 asserts it when it re-derives every id at every height after a reset to S0, and it is why
verification can still run a whole run of headers on one overlay (§5).

It is also what made the batched fast-forward *look* correct: the ids matched, the bits matched,
and the one thing that did not match was the one thing nobody was comparing.

## 3. `trunk_hash` is not invariant, and cannot be

Same 33 blocks, two cadences:

| | one commit per block | one overlay, one commit |
|---|---|---|
| links folded | 34 | 1 |
| overlay hashed per link | what block *k* changed vs trunk *k−1* | what the whole run changed vs S0 |
| `last_ctx_seed` values hashed | 34 | 1 (the final one) |
| checkpoints bound in | (0,h₀) … (33,h₃₃) | (33,h₃₃) only |

Four independent reasons the values differ, any one of them sufficient:

1. **It is a fold.** Thirty-four applications of `trunk_hash_next` against one.
2. **The composed overlay is a different object.** Cancellations are gone (§2), so the single digest
   does not even contain the information the thirty-four digests contain.
3. **Intermediate window seeds are never hashed.** Only the final `last_ctx_seed` enters the one
   digest.
4. **Intermediate checkpoints are never hashed.** Each per-block link binds its own `(height,
   block_hash)`; the batched link binds the tip's alone.

**So `trunk_hash` is a history commitment, not a state commitment.** That was the point: commit is a
GF(2) flip, XOR is self-inverse and commutative, so a trunk can return to a previous byte-state
exactly and two different histories can produce byte-identical trunks. A hash of the resulting bits
cannot tell those apart; a chained delta hash can.

The consequence is not "the identity is unreliable" but "**the identity is only as reproducible as
the cadence is uniform**". A protocol with one cadence gets a reproducible identity for free; a
protocol with two gets a value that means something different on each node. §6 is BNG choosing the
first.

## 4. The tip has no cadence freedom; only catch-up does

Mining never commits. `POST /mining/jobs` clones the base overlay per nonce attempt
(`ctam/src/server/rest/mining.rs`), losing attempts are dropped, and a win merely *retains* the
winning overlay. What reaches the trunk is the delta of the winning header alone — the search leaves
no trace. BNG then commits that retained overlay with the block's checkpoint
(`src/node/ctam_miner.cpp`, `StartMiningJob(..., keep_branch=true)` followed by
`CommitBranch(job.branch_key, height, hash)`).

One accepted block is therefore one commit, always, on every path that moves the tip: mining,
`ConnectBlock`, reorg. Cadence could only ever vary where blocks are applied in bulk —
fast-forward, reindex, `-ctamverifychain` — and every observed identity divergence traced to that.
Since §6 those paths commit per block too, so **BNG has one cadence and no path can produce an
identity another path could not.**

## 5. A multi-hash overlay is a verification object, never a commit source

Overlays carrying several headers' work do not go away, and should not. They stop being
**committable**, which is a different thing: committing one produces a link over a composed delta,
and §3 is the proof that no such link can land where the per-block chain lands. So the invariant is

> **every committed overlay carries exactly one header's work** — one CTA-SHA256 computation, whose
> digest is that block's id — except a rewind commit, which carries no new work at all and restores
> a recorded identity rather than chaining a new one.

That single rule covers the tip (§4) and fast-forward (§6) together, and it is what makes the two
cadences the same cadence.

What multi-hash overlays remain good for is the whole verification side, where nothing is committed
and the overlay is discarded:

- **Rewind plus one hash.** The common case: reach the state a header's parent left, hash the
  header there, discard. The overlay carries one computation, and it is thrown away rather than
  committed — the trunk never moves for a verification.
- **Running ahead of the trunk.** When the node is behind and holds a run of headers, one overlay
  can advance through all of them and produce every digest, because §2 says those digests are exactly
  the ones a per-block trunk would produce. This is how a run of work is checked as solid before any
  of it is accepted, and it costs one overlay instead of one trunk transition per header.
- **Speculative and what-if work.** Any question of the form "what would this header hash to from
  there" answers on an overlay and leaves no trace.

None of these are weakened by §6. They are the reason `clone_from` and `keep_branch` exist, and §6
only says that the *committing* path stops using them to batch. `keep_branch` is still exactly how
a committing path works — mining retains the winning overlay, a rebuild retains the one it just
hashed — it simply retains one header's work rather than sixteen.

**Do not try to enforce the invariant with `cxor_count`.** One CTA-SHA256 call runs `cxor` once per
injection round (`BranchCxorProvider::xor_bytes`, `ctam/src/server/rest/crypto.rs`), so the counter
scales with injections, padded blocks and `nMinorWorkRounds` — never 1 for one header. The
invariant is a client-side property: commit the overlay you created for one header, and nothing
else.

## 6. The naive fast-forward, and the two ways out of it

Call the cadence BNG used to have a **naive fast-forward**: composing N blocks onto one overlay and
committing once, entirely on the client side, to spend one commit where the tip would spend N.

Naive is not a slur about the code — it names precisely what it optimizes and what it does not
notice. It economizes on the expensive call by *coarsening the record that call writes*. The trunk
bits it produces are right (§2). The block ids are right (§2). The only thing it damages is the
history commitment, which is the one output nobody was checking, because the ids and the bits both
matched. It was found by writing the check.

Two ways to get the cost back without paying in identity, and they are not alternatives so much as
one now and one later:

**(a) One hash, one commit, over the existing API — taken.** N calls, N commits, N journal entries,
N identity links. Nothing new is needed from CTAM; the API already supports it, and it is what
mining has always done.

**(b) A CTAM-side run endpoint — not taken, [`../STATUS.md`](../STATUS.md) X-11.** It rests on one
observation: **what must not batch is the *commits*, not the *calls***. The identity is a fold over
commits and knows nothing about transport, so an endpoint that accepts a run and applies N discrete
commits produces the same N links, the same N journal entries and the same final `trunk_hash` as N
separate requests — and can call `save_state()` once instead of N times. Same semantics, one write,
nothing BNG-visible.

That is also why (a) could be taken now rather than waited on: the recovery path for its cost does
not require revisiting the cadence, so the cheap thing and the correct thing are not in tension.

What (a) buys, now that it is in:

- **The identity is reproducible.** A rebuilt node and a synced node report the same `trunk_hash`
  over the same chain, so CTAM-0008's cross-node-agreement claim holds for BNG rather than needing
  a qualification, and "did the rebuild reproduce the same trunk?" is answerable without the
  trunk-bits digest CTAM declines to expose (2^context_size bits).
- **The rewind window means what it says.** The journal is capped at `rewind_history_depth` entries
  (`trim_committed_branch_stack`). One entry per block makes a 288-entry window a 288-*block*
  window.
- **One cadence, so one thing to reason about.** No mid-segment rewind targets, so
  `EnsureCtamAlignedTo` asks for the common ancestor's own height and gets it.

### 6.1 The invariant this buys, stated as an invariant

> **`trunk_hash` is a function of the chain, and of nothing else.** Two nodes holding the same
> chain report the same trunk identity, whether they mined it, verified it from a peer, reindexed
> it, or reorged onto it.

This is a commitment, not an observation about the current code. Two properties give it, and it
survives exactly as long as both do:

1. **One hash, one commit, on every path** (§4, §6). The identity is a fold over commits, so the
   sequence of commits has to be a function of the chain. A path that folds several blocks into
   one commit folds several deltas into one link and lands where no other node can.
2. **A rewind restores rather than chains.** Undoing a commit pops back to the identity the
   landing state recorded — CTAM's own `rewind_restores_the_recorded_trunk_hash` — so a node that
   reorged away from a branch is left where it would have been had it never seen that branch. This
   one is not a cadence property and no cadence rule could substitute for it: a reorged node made
   strictly *more* trunk mutations than a node that synced the winner directly, so if a rewind
   chained a new link the two could never agree.

Guarded by
[`ctam_cross_node_trunk_identity.py`](../../../../../test/functional/ctam_cross_node_trunk_identity.py),
whose third case is the reorg: both nodes fork, the loser rewinds and replays, and the two
identities are asserted equal. Anything that reintroduces batching, or that makes a disconnect
chain forward instead of popping, fails there.

**What it does not make `trunk_hash`.** It is still not the right way to ask whether two nodes
agree on a chain — `(height, block_hash)` is, and it carries no assumption about the other side's
client at all. The invariant is about this engine being deterministic, which is what makes the
value worth recording, comparing across a restart, and using as a cache generation.

### 6.2 What it costs, and what is still unmeasured

From the measurement in [`10-trunk-and-branches.md`](10-trunk-and-branches.md) §4.1 rather than from
argument: a commit is **~9.7 ms at depth 288 and ~2.9 ms at depth 16**, against **~1.0 ms** for a
`cta_sha256` call. This multiplies a replay's commit count by up to sixteen.

That per-commit figure is dominated by the full side-file rewrite `commit_branch` performs every
time (`save_state()`, `ctam/src/state/machine.rs`) — which is what the depth scaling tracks: 2.9 ms
against a 0.39 MiB `committed_branches.bin`, 9.7 ms against 6.87 MiB. **The added cost is a property
of saving per commit, not of committing per block**, which is exactly what (b) removes and why (b)
is the follow-up rather than a competing design.

**Neither the new cadence nor the endpoint has been benchmarked.** `ctam/scripts/bench_rewind_journal.py`
is the instrument. Per [`../../../../CLAUDE.md`](../../../../CLAUDE.md), the paragraph above is a
prediction from an existing measurement, not a measurement of this change.

Memory does not move: the journal is bounded by depth, so per-block commits fill the same window
over fewer blocks rather than growing it. Retained-journal cost per entry (~1.78 MiB at depth 288)
is unchanged by this and is X-04's problem, not this one.

## 7. What changed

`CtamRestClient::ReplayAndCommitRun` (`src/crypto/ctam_client.cpp`) held the whole batching
decision. It now walks the run one step at a time: hash on an overlay created straight over the
trunk, commit under that step's own `(height, block_hash)`, next. No `clone_from`, and no
`DeleteBranch` — a commit clears the registry, so there is nothing left to release.

`CtamChainRebuild` commits on every `Accept()`. That also retires the limitation that a session
cannot know which block is its last ([`15-chain-rebuild.md`](15-chain-rebuild.md) §8.3): nothing is
ever in flight for `Finish()` to flush, so `Finish()` only drops a block that was hashed and never
adopted.

Two things went with the batching, because with one block per commit they described nothing:

- **`MAX_REPLAY_SEGMENT_BLOCKS`** — deleted. The constant was doing two jobs (batch size, and how
  far back the journal stays block-granular); it now has neither.
- **`starts_new_epoch`** on `CtamReplayStep` and `CtamChainRebuild::Step` — deleted, with the
  `epoch_length` plumbing that fed it in `BuildReplayRun` and `VerifyCtamChainByReplay`. A marked
  boundary meant "end the segment here"; every block ends its own segment now. The correctness
  constraint it existed for is still honored, and honored more strongly: a context transition is
  prepared against the parent checkpoint and consumed by the very next commit, which is that
  block's own.

`EnsureCtamAlignedTo` (`src/node/ctam_sync.cpp`) stopped walking backward from the common ancestor
looking for a real checkpoint inside a segment. Every committed block has its own operand, so it
rewinds to the ancestor's own height or fails.

## 8. What observes it

The equivalence in §2 and the divergence in §3 are separable claims and want separate coverage.
Two variants of one scenario, at the CTAM API level and through a node:

- **Baseline.** Mine a chain block by block, committing each, recording `trunk_hash` at every
  height. This is
  [`ctam_chained_trunk_hash.py`](../../../../../test/functional/ctam_chained_trunk_hash.py) case 5.
- **Single overlay.** Reset to S0, then re-derive the same headers on one overlay chained with
  `clone_from`, committing nothing until the last, and commit once at the tip. Every digest must
  equal the baseline's id at that height, and the final trunk bits must agree. The identity must
  **not** match — one link against N. That is §3 as an executable statement, and it is the sharpest
  form of it: maximal cadence difference over an identical block sequence. Nothing in BNG commits
  this way any more; the case exists to keep §3 falsifiable.

The single-overlay variant is only valid while the context size is constant across the run; a resize
transition must be consumed by a commit, so a size change cuts the overlay. The test asserts that
rather than assuming it.

The fast-forward path now joins the baseline, and four tests say so:

- [`ctam_cross_node_trunk_identity.py`](../../../../../test/functional/ctam_cross_node_trunk_identity.py)
  is the §6.1 invariant as an executable statement: two nodes, one mining and one verifying from
  the wire, agree at every step; then they fork, the loser rewinds and replays, and they agree
  again. The fork case is the only coverage of the rewind-restores property from BNG's side.

- [`ctam_reindex_state_identity.py`](../../../../../test/functional/ctam_reindex_state_identity.py)
  mines 30 blocks, records the tip's `trunk_hash`, reindexes, and asserts the rebuilt trunk reports
  **the same** identity. This is the test that found the problem — it was written to compare
  identities, could not, and pinned the divergence as correct instead.
- `ctam_chain_rebuild_tests.cpp/rebuild_converges_with_fast_forward` asserts a session-driven
  rebuild and a fast-forward handed the same ids reach the same `trunk_hash`, not merely the same
  trunk fingerprint.
- `ctam_miner_tests.cpp/replay_fast_forward_commits_one_block_at_a_time` pins the cadence at the
  wire: 50 blocks, 50 commits, zero `clone_from`, zero branch deletes.
