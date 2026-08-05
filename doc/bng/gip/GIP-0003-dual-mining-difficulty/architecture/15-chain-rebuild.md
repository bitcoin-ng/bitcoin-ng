# 15 — Chain rebuild: `-reindex` and `-loadblock`

**Architecture.** How a node rebuilds its block index from `blk*.dat` bytes when a block's id is
not in those bytes. This was missing functionality, not a defect in an existing path: nothing on
the CTAM client side had ever known about the import.

**Status: implemented.** `CtamChainRebuild` in [`../../../../../src/crypto/ctam_client.h`](../../../../../src/crypto/ctam_client.h),
driven from `ChainstateManager::LoadExternalBlockFile`. §8 records where the built thing differs
from the design below and why — read it before trusting §3 or §4 as a description of the code.

The write rule this assumes: [`11-write-discipline.md`](11-write-discipline.md). The ordering
contract: [`12-orchestration.md`](12-orchestration.md). Startup order and the derived-cache
contract: [`13-startup-and-persistence.md`](13-startup-and-persistence.md). Why an id cannot come
from the bytes: [`../spec/03-block-identity.md`](../spec/03-block-identity.md).

---

## 1. The problem

A block's id **is** its CTA-SHA256 digest, replayed against its parent's CTAM state. It is not
derivable from the block's serialized bytes on either side of the wire.

`-reindex` discards the block index and rebuilds it by scanning `blk*.dat` for magic bytes and
handing each block to the acceptance path. Under Core that worked because the id was `SHA256d` of
the header — a pure function of the bytes on disk. Under GIP-0003 it is not: rebuilding the index
means *re-deriving* every id, and each derivation needs the state its parent produced.

So a reindex is a forward replay from genesis that produces identity as it goes. Nothing in the
tree does that today.

## 2. What exists, and why it does not fit

`CtamRestClient::ReplayAndCommitRun` (`src/crypto/ctam_client.cpp`) is the fast-forward. Its
shape is exactly what a rebuild wants:

- the run is cut into context-homogeneous segments of at most `MAX_REPLAY_SEGMENT_BLOCKS` (16),
  with the final 16 blocks left one commit each so near-tip rewinds keep block granularity;
- inside a segment **one overlay branch advances**:
  `PostCtaSha256Message(work, difficulty, keep_branch=true, clone_from=branch_key)` followed by
  `DeleteBranch(previous)`. The first step of a segment passes no `clone_from` and starts fresh
  off the trunk;
- each segment ends in one `CommitBranch(branch_key, bng_height, bng_block_hash)`.

Callers: `EnsureCtamAlignedTo`'s rewind-and-replay and reset-and-replay paths
(`src/node/ctam_sync.cpp`), the single-block commit on connect, and `-ctamverifychain`
(`src/validation.cpp`).

**The mismatch is in the signature.** `CtamReplayStep` takes `bng_block_hash` as an **input**.
Every caller has one because it comes off an existing `CBlockIndex`. During a rebuild the id is
the *output* — the digest that step is about to produce. `bng_height` is available, since a BNG
header carries its own height ([`../spec/04-header-format.md`](../spec/04-header-format.md)), but
the hash is not.

That single difference is the whole reason fast-forward cannot serve the import, and it
generalises: **a procedure that takes `bng_block_hash` as an input cannot serve a path where the
id is the output.**

## 3. The rebuild procedure

A sibling of `ReplayAndCommitRun`, in the same file, sharing its segmentation and resize
handling. Same one-branch advance, same commit cadence. Two differences:

1. the digest each step produces is handed **out**, and becomes that block's id and that
   segment's checkpoint hash;
2. the per-step callback may **reject**. If the caller's `CheckHeaderProofOfWork` or `AcceptBlock`
   refuses the block, the run stops there and the segment is not committed. `observe_step` cannot
   express this — it only observes.

The base is **genesis**. A rebuild that starts from nothing does
`AdminReset(context_size, persist=true)` to reach the initial trunk state S0 — *pre-genesis*, where
the committed block is null and the checkpoint metadata is void — and then commits genesis onto it.
The base is therefore a committed block with a real `(height, hash)` checkpoint like any other. 

**No new CTAM server primitives.** `POST /crypto/cta_sha256` with `clone_from` + `keep_branch`,
and `POST /branches/{key}/commit`, are the entire API surface this needs.

### Constraints it must respect

Each is a CTAM architecture invariant, not an inference — see
[`10-trunk-and-branches.md`](10-trunk-and-branches.md):

- **Any trunk change clears `machine.branches` wholesale.** The working branch dies at every
  commit, so each segment starts fresh off the trunk. `ReplayAndCommitRun` already does this;
  creating a branch is O(1), so it costs nothing.
- **`context_size_difficulty` must equal the live `context_size`,** so a segment is
  context-homogeneous. Reuse the existing segmentation and `AdminResizeContext` handling rather
  than reimplementing it.
- **Difficulty comes from the trusted period requirement, never the header's own claims.**
  `ExpectedWorkRequirements(pindexPrev, header, params)`; the parent `CBlockIndex` exists because
  blocks are accepted in order. Same rule `-ctamverifychain` follows.
- **BNG owns acceptance.** The digest is checked with `CheckHeaderProofOfWork` before the block is
  accepted. CTAM is never asked to decide validity.

### Ordering: buffer before hashing

An advancing branch is linear. A block file need not be: `feature_reindex.out_of_order()`
deliberately swaps blocks 2 and 3 on disk, and `-loadblock` has the same shape through
`memory_unknown_parents`.

**Decided: scan the file into a parent→child map first, then feed the procedure a linear run.**
This costs a pre-pass over the file and keeps the branch strictly linear — one code path, and the
branch never has to be abandoned and rebuilt because a child arrived early. The alternative —
keeping the linear run for the in-order spine and letting deferred children fall back to the
per-header anchor path — was rejected: it leaves two verification paths for the same operation,
and the fallback is the expensive one.

## 4. Wiring: the import must be a coordinated CTAM operation

Three things have to be true before the procedure can run at all. Each is independently a defect.

### 4.1 The import runs before CTAM coordination exists

`AppInitMain` starts the `initload` thread, which immediately runs `ImportBlocks()`. But
`node.ctam_sync` is constructed and `node.ctam_notifications` registered in Step 12, which the
main thread reaches only after blocking for the genesis tip. So the whole scan runs with **no
reconciler and no commit hook**, racing the one-shot `EnsureAlignedTo` that fires the moment
genesis activates.

Both must be constructed before the `initload` thread starts. `node.ctam_mining` already exists
by then. The Step 12 reconcile, the genesis self-check and `-ctamverifychain` stay where they are
— see [`13-startup-and-persistence.md`](13-startup-and-persistence.md) for why that order is
deliberate.

### 4.2 `CommitConnectedBlock` must handle height 0

Moving construction earlier exposes a callback that has never fired: genesis activates inside
`LoadExternalBlockFile` before Step 12, so `BlockConnected(genesis)` is never delivered to
`CtamNodeSync`. Once it is, `CommitConnectedBlock` finds `CtamTrunkMatchesBlock(status, 0, …)`
false against S0 — whose `bng_height` is `nullopt` — and must commit genesis.

Genesis is an ordinary block: its state S1 is one commit above the initial trunk state S0, and it
is committed at `(0, hashGenesisBlock)` like every other block at its own height. What is
different is only the *base*: S0 carries no `(height, hash)` pair to pass as a precondition, so
this is the one commit whose base is asserted by identity instead. `CommitCtamGenesis()`
([`../spec/08-genesis-and-height-zero.md` §4](../spec/08-genesis-and-height-zero.md#4-genesis-is-committed-the-s0-to-s1-transition))
makes that assertion and is what the height-0 arm calls.

### 4.3 A cannot-tell silently abandons the file

`LoadExternalBlockFile` breaks out of its scan on `state.IsError()` and logs nothing;
`ImportBlocks` then prints "Reindexing finished". A `BRANCH_STATE_MISMATCH` becomes
`state.Error("ctam-state-mismatch: …")`, so a CTAM cannot-tell silently truncates the rebuild and
reports success.

It must log the state and surface a fatal import error, as `ImportBlocks`'s own
`ActivateBestChain` failure already does. This is worth fixing on its own merits: a transient
CTAM error mid-import must never read as a completed reindex.

## 5. Where the digest is handed over

`AcceptBlock` already takes a `known_pow_hash` parameter, and the mining paths already use it —
this is the same mechanism [`../tests/header-change-playbook-aka-broken-tests.md`](../tests/header-change-playbook-aka-broken-tests.md)
§1 describes for blocks the node mined itself. The rebuild hands the digest over the same way, so
no new plumbing is added to the acceptance path and `GetPowHashOnce` is not consulted during a
rebuild at all.

Expose the procedure through `CtamNodeSync` so the trunk mutex and
`InvalidateCtamVerificationBranches` are handled the way every other transition in that file
handles them. `blockstorage.cpp` stays free of CTAM knowledge.

## 6. What this is observed by

Two properties, and neither is covered by anything that exists today.

`ctam_restart_coordination.py` covers every way the *trunk* can be wrong relative to a chain that
is already on disk — its `assert_fast_forwarded()` measures `rewind_depth`, which counts commits.
It has no case where the chain is rebuilt from bytes, which is why it passes while every reindex
test fails. It is not evidence about this path in either direction.

**Unit tests come first, before any functional test is touched.** The rebuild procedure is a
client-side state machine over a documented REST surface, and it is cheaper and sharper to pin at
that level than through a node restart. At minimum:

- a run whose digests define the checkpoints converges to the same trunk as an equivalent
  `ReplayAndCommitRun` over the same headers with their ids supplied;
- a rejecting per-step callback stops the run and leaves the segment uncommitted;
- the branch is not retained across a commit, and the next segment starts from the trunk;
- a run crossing a context-size transition segments at the boundary;
- the parent→child pre-pass linearises an out-of-order file, and refuses one with a cycle or a
  missing parent.

Then the functional side: a rebuilt chain comes back at full height with the trunk on its tip,
and the rebuild commits strictly fewer times than it replays blocks.

## 7. Cost

Unmeasured, and stated as such. `feature_reindex.continue_reindex_after_shutdown()` reindexes
1500 blocks, which is the case that will say whether the procedure holds up; per
[`../README.md`](../README.md)'s standing rule, nothing here claims a cost that has not been
benchmarked. That case is currently unreached — it times out earlier, mining its 1500-block
fixture (§8.6).

What has been observed is the commit ratio, which is what the cadence exists for: a 12-block
reindex rebuilt 12 ids in 4 trunk commits.

One thing still worth measuring rather than reasoning about: CTAM serializes every mutating
endpoint against every other on one machine-wide lock, so a long rebuild is a long period during
which that server answers nothing else. On a node doing nothing but rebuilding its own index that
is fine. It is worth knowing the number before assuming it stays fine.

## 8. What was built, and where it differs

Six differences from §3–§6. Each is a decision, not a shortcut, and each is here because trusting
the sections above as a description of the code would mislead.

### 8.1 A session, not a run with a rejecting callback

§3 says the procedure is a run whose per-step callback may reject. It cannot be: **the order the
blocks must be replayed in is only knowable one block at a time.** A block's successor is the
record whose `hashPrevBlock` is that block's id, and that id is exactly what the step is about to
produce. There is no run to hand over.

So `CtamChainRebuild` is a session the caller drives — `Advance` / `Accept` / `Discard` /
`Finish` — and the caller owns the ordering. `Advance` deliberately does not consume the step: the
branch it produced is held aside until `Accept`, so a rejected block leaves the tip exactly where
it was. That is the rejection semantics §3 wanted, in the only shape the ordering allows.

### 8.2 The parent→child pre-pass already existed

§3 decided to "scan the file into a parent→child map first, then feed the procedure a linear run."
That pre-pass was not written, because `LoadExternalBlockFile` already is one: a record whose
parent is not yet in the index waits in `blocks_with_unknown_parent` (`-reindex`) or
`memory_unknown_parents` (`-loadblock`) and is drained after its parent lands. **The acceptance
order it produces is already parent-before-child**, which for a single chain is exactly the linear
run the branch requires.

Writing a second one would have been a second ordering mechanism competing with the first. Instead
the guarantee is checked rather than assumed: `Advance` declines any block that does not extend its
own tip, and the caller falls back. `feature_reindex.out_of_order()` — which swaps two blocks on
disk on purpose — passes on this path.

### 8.3 The granular tail cannot be reproduced

`ReplayAndCommitRun` leaves its final `MAX_REPLAY_SEGMENT_BLOCKS` blocks at one commit each, so
near-tip rewinds keep block granularity. A session cannot: it never knows which block is its last.
The last commit therefore spans up to a full segment. That is the same shape `EnsureCtamAlignedTo`
already walks back through when a rewind target lands inside a fast-forward segment
(`ctam_sync.cpp`), so nothing new had to learn about it.

### 8.4 "The importer owns the trunk", instead of moving construction earlier

§4.1 proposed constructing `node.ctam_sync` and registering `node.ctam_notifications` before the
`initload` thread starts. Only the first half of that would have helped, and the second half would
have been actively wrong: `ImportBlocks` ends with a bulk `ActivateBestChain` that connects the
whole rebuilt chain, and a registered hook would then try to commit block 1 onto a trunk already at
the tip.

What landed is one rule instead. **While `m_blockman.LoadingBlocks()` is true, the import owns the
trunk**:

- `CtamNodeSync`'s tip-movement hooks (`CommitConnectedBlock`, `RewindDisconnectedBlock`,
  `CommitReorgPivot`, `RepairActiveTip`) return immediately;
- Step 12's startup reconcile, genesis self-check, `-ctamverifychain` and recent-proof recheck are
  all deferred. Each reads or moves the trunk and assumes a settled chain; each would otherwise
  block on the trunk mutex until the import released it, turning startup into a synchronous wait on
  a reindex, and then measure a chain that had moved underneath it;
- `ImportBlocks` hands the trunk back aligned, through `FinishCtamChainImport`.

This also resolves a lock cycle the original proposal would have created. The rebuild session holds
the trunk mutex and then takes `cs_main` — the direction reconciliation already uses. A live
`CommitConnectedBlock` goes `cs_main` → generation → trunk. Both at once is a cycle; the hooks
standing down is what removes it.

### 8.5 `blockstorage.cpp` gained one CTAM call

§5 wanted it free of CTAM knowledge. It has exactly one line, `FinishCtamChainImport(chainman)`,
because that is where the import ends and nowhere else knows when that is.

### 8.6 What is fixed, and what is still open

`-reindex` and `-reindex-chainstate` now rebuild the chain, out-of-order files included. What
`feature_reindex` still fails on is unrelated to this path: `continue_reindex_after_shutdown()`
mines a 1500-block fixture in one `generate` call, which exceeds the framework's 30 s RPC timeout
before any reindex begins.

Still open, deliberately: a **genuine fork inside a block file**. The branch is linear, so only one
child of a fork point can be on it; the others are declined by `Advance` and fall back to the
ordinary per-header path, which for a deep fork cannot anchor and will not accept them. Side blocks
are not needed for the active chain and are re-fetched from the network if they matter, so this
degrades rather than corrupts — but it is a real gap, not a covered case.
