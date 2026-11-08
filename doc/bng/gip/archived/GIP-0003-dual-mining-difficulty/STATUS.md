# GIP-0003 — open work

**This is the only tracker.** Consolidated 2026-08-03 from fourteen separate lists (§Provenance).

Rules, so it stays the only one:

- **No other document may carry a GIP-0003 checkbox or work list.** Not a spec file, not an
  analysis note, not the repository-root [`TODO`](../../../../TODO), not `doc/ctam/`. They link
  to an id here.
- Ids are **permanent**. An item that closes is deleted from this file and recorded in
  [`ChangeLog.md`](ChangeLog.md); its id is never reused. So this list shrinks over time.
- [`ChangeLog.md`](ChangeLog.md) holds what *landed*. This file holds only what is *open*.
- Nothing here is a measurement unless it says so. Per
  [`CLAUDE.md`](../../../../CLAUDE.md), a cost claim without a benchmark is not an argument.

Prefixes: `C` consensus · `H` hashing/identity · `X` CTAM architecture · `O` orchestration ·
`L` locking · `P` p2p & anti-DoS · `T` tests & harness · `D` documentation.

---

## C — Consensus

### C-01 Restate the consensus rules from first principles
[`doc/bng/consensus-rules.md`](../../consensus-rules.md) predates most of the cascade in the
[README](README.md). Restate it against the tree and reconcile it with `spec/`, which is now the
GIP-local statement of the same rules.
*Done when:* every rule in `consensus-rules.md` either cites a `spec/` section or is the only
statement of that rule, with no third position anywhere.

### C-02 A pinned memory dial still consumes its retarget boundary
At the floor `m = 27` the memory dial cannot step down, so a memory week's boundary adjusts nothing
and the energy dial is not consulted. On a chain running uniformly slow, consecutive boundaries can
land on the same parity; the model measured a worst phase of **~4 years** to recover
([`analysis/model/README.md`](analysis/model/README.md), S5 and notebook 02 test 3). This is a
cadence problem, not a step-size problem, and `{-1,0,+1}` does not help. Candidate fix: hand a
pinned dial's boundary to the other dial.
*Done when:* either the hand-over rule is specified in
[`spec/01-retarget-schedule.md`](spec/01-retarget-schedule.md), or the exposure is accepted in
writing in [`rationale/decisions.md`](rationale/decisions.md).

### C-03 Confirm nothing re-checks genesis proof-of-work
`CheckCtamProofOfWork` requires a `pindexPrev`, so genesis is not CTAM-verified on the normal path.
Confirm no other path re-checks it before the configured genesis nonce is trusted.
*Done when:* the paths are enumerated in [`spec/03-block-identity.md`](spec/03-block-identity.md).

### C-04 A future-timestamp header is blacklisted permanently
`ProcessBlockHeader()` caches the preimage id of every header `ContextualCheckBlockHeader()`
rejects (`src/validation.cpp:4517`), and answers `duplicate-invalid` to those bytes forever after
(50,000 entries, FIFO). One of those rejections is `time-too-new` — and that is the single
rejection reason the passage of time cures.

Core does not mark such a header failed, deliberately. Here the same bytes can never be accepted,
however long the node waits.

Caught by `feature_block.py`, whose "Accept a previously rejected future block at a later time"
case advances mocktime two hours, re-sends the block, and gets
`peer=54: invalid header received (duplicate-invalid)`. The test then waits for a tip that can
never arrive and is killed at the 600s time-box — which is why this read as a timeout rather than
a rejection.

Beyond the test: with ordinary clock skew a peer's slightly-early block becomes permanently
unacceptable to this node, and every later re-announcement of it is refused too. That is a
liveness hazard, not just a test failure.

`BLOCK_MISSING_PREV` is already correctly excluded from the cache — both `prev-blk-not-found`
returns bypass it — so the structure's intent is right and the gap is `BLOCK_TIME_FUTURE`
specifically.
*Done when:* a header rejected only for a future timestamp is accepted once its time arrives, and
the set of results the cache is allowed to remember is written down rather than being "whatever
`state.IsInvalid()` covers".

## H — Hashing and identity

### H-01 Audit the identity change against the tree and record the verdict
The tree has `GetPowHash`, `GetHeaderPreimageId` and no `src/headerssync.cpp`; the contract
document described the change as unstarted until 2026-08-03. Walk the call-site groups in
[`spec/03-block-identity.md`](spec/03-block-identity.md) §4–§5 once and record, per group, landed or
not. **This is the item that decides whether GIP-0003 is feature-complete.**
*Done when:* §4 and §5 carry a per-group verdict, and any residue is a numbered item here.

### H-02 The byte-order regression vectors
The four `nBits = 0x1d00ffff` vectors in [`spec/02-work-requirements.md`](spec/02-work-requirements.md)
§5 must be pinned on both sides — `src/test/bng/ctam_miner_tests.cpp` and
`test/functional/test_framework/ctam_block_solver.py` — reusing the daemon's copies verbatim. The
first two are byte-reverses of each other, so passing both is what proves the digest is read
little-endian. Must not be skipped for looking tautological: this is the test that would have caught
the original bug.

### H-03 Regenerate caches and hard-coded hashes for the identity change
Regtest caches under `build_all_test/test/cache`, persisted CTAM state directories, and every
hard-coded block hash in the functional suite. Prerequisite for T-01; the same five-group pattern as
every prior header change ([`tests/header-change-playbook-aka-broken-tests.md`](tests/header-change-playbook-aka-broken-tests.md)).

### H-04 The nonce comes first in the header
`nNonce` moves to bytes 0–3 of `CBlockHeader`, ctam's CTAM-0010, so that every CTA-XOR call
depends on the nonce, and the proof of work is `cta_sha256d`. Regtest's genesis is re-mined and its
hash replaced in `src/kernel/chainparams.cpp`; the other networks wait for the Rust server. Every
`nonce_offset` use goes. Step 2 of [`architecture/17-ctam-1-client.md`](architecture/17-ctam-1-client.md).

## X — CTAM architecture

### X-02 Bounded reset fallback
Beyond the rewind window, reconciliation resets and replays **from genesis** — `O(chain length)`.
Core's equivalent is `O(reorg depth)` and merely needs the network. A coarse periodic full-state
snapshot would make it `O(distance to snapshot)`. This is what makes 288 sufficient rather than a
compromise; without it, X-03 is not takeable.

### X-03 `max_backing_drift_bits` 2 → 0
Recommended alongside the depth raise, **not taken**. At 2, a shrink keeps the old backing pinned
until every entry at the larger size drains — ≤288 blocks, ~2 days, and the absolute waste scales
with the live context (~1 GiB at ctx 33). That lands exactly where the shrink was supposed to help.
At 0 the runway resets at each shrink boundary instead, which needs X-02 to be cheap. Decide with
X-02.

### X-04 Journal representation compaction
Measured at **~460 B per overlay entry**, 6.4× the estimate — ~0.5 GiB of RSS at depth 288 and the
floor context, against a 16 MiB trunk. Consensus-free and landable at any time. Two fixes are
costed: narrow integer keys (~10 MB) and frozen sorted vectors (~4.7 MB); the ~6.2 B/entry disk cost
predicts the second well. **Recommended before mainnet**, not required for correctness.
*If the first is taken:* key by the narrowest integer holding `ctx_size` bits, **never a hardcoded
`u32`**, or the memory dial is silently capped at 32.

### X-05 assumeutxo background chainstate
`POST /admin/state/load` gives the active snapshot chainstate a pre-baked trunk, and the client
exposes it fully. Simultaneous BACKGROUND revalidation would need a second independent CTAM state
machine. Currently a **documented unsupported topology**, deliberately. Decide whether it stays
unsupported or gets a second daemon.

### X-06 Rename the tip preconditions
`expect_height` / `expect_block_hash` read as "the block I expect to produce", which is unknowable
at request time. They assert the **trunk's committed checkpoint**. BNG side is free — the client
surface is still unnamed; use `expected_trunk_height` / `expected_trunk_block_hash` and confine the
wire names to serialization. CTAM side needs an upstream proposal. Cosmetic but load-bearing: this
is a fail-closed consensus precondition and the name invites sending it wrong or omitting it.

### X-07 Adopt CTAM 0.7.0's `trunk_hash`
CTAM-0008 replaced the inferred `trunk_key: u64` with a chained 32-byte `trunk_hash`, and made the
initial state **S0** computable by BNG from `context_size`, `resize_seed_blob_sha256` and
`init_b0_with_random_blob_seed`. The plan is [`spec/09-trunk-hash-adoption.md`](spec/09-trunk-hash-adoption.md):
wire type, `ComputeCtamS0`, one `CtamIsAtInitialState()` behind a header, the collapsed cache match,
and the fixtures. Coupled upgrade — a 0.7.0 server does not interoperate with a node built against
0.6.0, and pre-v6 state directories are refused.
*Done when:* the node builds and its suite is green against a 0.7.0 CTAM server, with the two
cross-repo S0 fixed vectors asserted in the C++ suite.

### X-08 The resize seed blob is not pinned to the network
`resize_seed_blob_sha256` is parsed off `/status` (`src/crypto/ctam_client.cpp:382`) and compared
against nothing. Two nodes with different blobs derive different block ids from the same headers
and nothing says so. X-07 makes the check free — the digest is an S0 input — but the constant still
has to be chosen per network. B_0 is the blob on every network
(`ctam_init_b0_with_random_blob_seed = true`; see `CLAUDE.md`, "B_0 is the seed blob, never zeros").
*Done when:* `Consensus::Params` carries both values for every network, sourced from a running
0.7.0 server against the real blob, and a mismatch is a startup error.

### X-08c CTAM-0008's cross-node-agreement claim is cadence-conditional
CTAM-0008 lists *"cross-node agreement: two CTAM instances that replayed the same chain must report
the same `trunk_hash`"* without saying what it depends on. It is true exactly when both instances
committed at the same cadence, and BNG spent a while as the counterexample: a reindexed node and a
normally-synced node held the same chain, the same block ids and byte-identical trunk bits, and
reported different identities.

**BNG now holds the strong form as an invariant** — same chain, same identity, on every path
including a reorg
([`architecture/16-trunk-hash-and-overlays.md`](architecture/16-trunk-hash-and-overlays.md) §6.1,
guarded by
[`test/functional/ctam_cross_node_trunk_identity.py`](../../../../test/functional/ctam_cross_node_trunk_identity.py)).
It rests on one property from each side: BNG's uniform commit cadence, and CTAM's rewind restoring
the recorded identity rather than chaining a new link. The second is upstream's to keep.
*Done when:* CTAM-0008 states the condition rather than the bare claim — a `trunk_hash` comparison
across clients with different commit cadences is meaningless rather than alarming — and names
rewind-restores as a load-bearing part of it rather than an incidental property.

### X-09 `g_ctam_tip_generation` may be redundant
CTAM-0008 §8 retires the upstream `trunk_revision` counter because `branch.parent == trunk_hash` is
now a sound generation check that survives a restart. `g_ctam_tip_generation`
(`src/node/ctam_miner.cpp`) serves the same purpose on the BNG side. Deliberately **not** folded
into X-07 — it rewrites the orphan path and wants its own tests.
*Done when:* it is either removed with coverage, or a comment records what it still catches that
the hash comparison does not.

### X-10 Price the per-block fast-forward cadence
**The cadence itself landed** — `ReplayAndCommitRun` and `CtamChainRebuild` commit once per
CTA-SHA256 computation, `MAX_REPLAY_SEGMENT_BLOCKS` and `starts_new_epoch` are deleted, and
[`test/functional/ctam_reindex_state_identity.py`](../../../../test/functional/ctam_reindex_state_identity.py)
asserts a reindexed chain and a mined chain report the same `trunk_hash`. Rationale, mechanism and
the invariant it establishes — *every committed overlay carries exactly one header's work* — in
[`architecture/16-trunk-hash-and-overlays.md`](architecture/16-trunk-hash-and-overlays.md).
**What is open is the number.** Nobody has measured a replay under the new cadence.
*Predicted, not measured,* from
[`architecture/10-trunk-and-branches.md`](architecture/10-trunk-and-branches.md) §4.1: a commit is
~9.7 ms at depth 288 against ~1.0 ms for a hash, so this multiplies a replay's commit count by up
to 16. That per-commit figure is dominated by the full side-file rewrite `commit_branch` performs
every time (`machine.rs`, `save_state()`), which is what the depth scaling tracks — 2.9 ms at depth
16 against a 0.39 MiB file, 9.7 ms at 288 against 6.87 MiB. If that holds, the cost is a property
of saving per commit rather than of committing per block, and **X-11** is where it goes away.
*Done when:* `ctam/scripts/bench_rewind_journal.py` has priced a reindex of a realistic chain under
this cadence, and the figure is recorded in
[`architecture/16-trunk-hash-and-overlays.md`](architecture/16-trunk-hash-and-overlays.md) §6.2 in
place of the prediction.

### X-11 CTAM-side run endpoint: N commits, one `save_state()`
Per-block commits mean per-block side-file writes, and that write is where the measured per-commit
cost lives (X-10). An endpoint that accepts an oldest-first run and applies N *discrete* commits
server-side produces the same N identity links, the same N journal entries and the same final
`trunk_hash` as N separate requests, and can persist once at the end.
**Nothing BNG-visible changes** — same semantics, fewer writes — which is why the cadence did not
wait for it. What must not batch is the *commits*; how many HTTP calls carry them is free, because
the identity is a fold over commits and knows nothing about transport.
CTAM-side proposal, so it is upstream work. Note the crash story is the one thing that genuinely
differs: N commits with one save means a crash mid-run loses the tail, which is what
`EnsureCtamAlignedTo` already repairs on the next start, but the endpoint has to say so.
*Done when:* either the endpoint exists upstream and `ReplayAndCommitRun` uses it for runs above
some length, or X-10's measurement shows the per-block cost is affordable and this is closed as
unnecessary.

### X-12 The bootstrap starts the ctam 1.0 prototype
`test/ctam/ctam_server_bootstrap.py` launches `python3 -m ctam_proto.server` from
`CTAM_REPO_ROOT` with `--n 27`, `--blob` and regtest's `--genesis-header`, instead of building
Rust. Step 1 of [`architecture/17-ctam-1-client.md`](architecture/17-ctam-1-client.md); lands with H-04.

### X-13 `CtamRestClient` on the seven routes
The client type shrinks to `Info`, `Blocks`, `Context`, `Connect`, `Mine`, `AdminReset`, and
dispatches on the API's eight error codes. Step 3 of [`architecture/17-ctam-1-client.md`](architecture/17-ctam-1-client.md).

### X-14 One epoch length on every network
Retarget interval 1008 everywhere, regtest timespan one week, retargeting off by default on
regtest, no resize call. Step 5 of [`architecture/17-ctam-1-client.md`](architecture/17-ctam-1-client.md).

## O — Orchestration

### O-01 The trunk-position fast path in `VerifyHeader`
`CtamTrunkMatchesBlock` still short-circuits verification by reading where the trunk sits, and a
test pins the behaviour — so it is a standing decision, not an oversight. It is the one place
acceptance reads local trunk position, which
[`spec/06-header-validation.md`](spec/06-header-validation.md) requires never to vary by local
state. The predicate only fires when the trunk already sits on the header being verified, which a
node reaches only by mining or connecting it — so the divergence window is narrow. Narrow is not
absent, and the doc and the code currently disagree in writing.
*Done when:* it is deleted, or [`architecture/11-write-discipline.md`](architecture/11-write-discipline.md)
records why a trunk-position fast path is sound and bounds its scope.

### O-02 Pin the single-writer invariant
Two artefacts are missing: a comment on `GetCtamTrunkMutex()` stating the rule, and a test that
fails if verification regains a trunk call. The existing test asserts trunk *state* is unchanged,
which is weaker — a call that mutates and restores would pass.

### O-03 Ordered transition intent queue — unverified
Grepping `ctam_sync.h` finds no queue member or type, only a passing mention of "callbacks queued by
earlier tip movement". Either the capture-under-`cs_main` / drain-off-lock shape lives elsewhere, or
it is not implemented and the reorg shape is still implicit in the validation-interface stream.
Not resolvable by reading. Note that the repair machinery would mask an absent queue in ordinary
operation, so its apparent health is not evidence.

### O-04 Verification must not disturb an active mining job
No test asserts that verifying during an active mining job neither cancels it nor returns
`409 mining-job-running`. The existing tip-change test asserts the opposite claim. This is precisely
the invariant that keeps verification and mining decoupled as the code changes.

### O-05 A non-mining node's trunk tracks the tip
No unit coverage found for connect / disconnect / reorg on a node that never mines. May be covered
functionally by `ctam_node_isolation.py`; unverified.

### O-06 The chain-rebuild procedure — **done**
`-reindex` and `-loadblock` must re-derive every block id, because an id is not in the bytes
([`spec/03-block-identity.md`](spec/03-block-identity.md)). `ReplayAndCommitRun` cannot serve that:
it takes `bng_block_hash` as an *input*, and during a rebuild it is the *output*.
Built as `CtamChainRebuild` (`src/crypto/ctam_client.{h,cpp}`), driven from
`ChainstateManager::LoadExternalBlockFile`; a session rather than a run, for the reason in
[`architecture/15-chain-rebuild.md`](architecture/15-chain-rebuild.md) §8.1.
*Done:* `feature_reindex`'s four `reindex()` cases and `out_of_order()` pass; a 12-block reindex
rebuilt 12 ids in 4 trunk commits, and the trunk comes to rest on the rebuilt tip.

### O-07 The import runs outside CTAM coordination — **done**
`ImportBlocks()` ran on the `initload` thread with no reconciler and no commit hook, racing Step
12's one-shot `EnsureAlignedTo`. Resolved by one rule rather than by reordering construction:
while `m_blockman.LoadingBlocks()` is true the import owns the trunk — the tip-movement hooks stand
down, the four Step 12 CTAM steps defer, and `FinishCtamChainImport` hands the trunk back aligned.
See [`architecture/15-chain-rebuild.md`](architecture/15-chain-rebuild.md) §8.4 for why registering
the notifications earlier would have been worse, and for the lock cycle this removes.
Both consequences are fixed too: `CommitConnectedBlock` commits genesis onto the initial trunk
state instead of skipping height 0, and a mid-import `state.IsError()` is now a logged fatal import
error instead of a silent `break` followed by "Reindexing finished".

### O-08 A fork inside a block file is not rebuilt
The rebuild branch is linear, so at a fork point in `blk*.dat` only one child can be on it. The
others are declined by `Advance()` and fall back to the ordinary per-header path, which for a deep
fork cannot anchor. Side blocks are not needed for the active chain and are re-fetched if they
matter, so this degrades rather than corrupts — but nothing covers it, and nothing warns.
Detail: [`architecture/15-chain-rebuild.md`](architecture/15-chain-rebuild.md) §8.6.
*Done when:* a block file containing a stale branch reindexes with every block accounted for, or
the blocks that cannot be rebuilt are counted and logged rather than silently dropped.

### O-09 A node can refuse to restart on its own chain after a reindex
`wallet_basic.py` reindexes node0 (`-reindex` at line 470), the rebuild succeeds — *"Rebuilt 218
block id(s) on a CTAM overlay branch in 55 trunk commit(s); trunk at BNG height 218"* — and two
ordinary restarts later the node **aborts startup on a chain that is fine**:

```
Error: Block index corruption: block 0813a649…dcfc at height 217:
CTA-SHA256 digest does not meet the expected work requirement. Restart with -reindex to recover.
```

The two restarts in between are the tell. Both ended in `RecheckRecentBlockProofs()` returning
*cannot tell* with `409 rewind-history-mismatch: retained branch history does not match rewind
target`, at heights 214 and 216 — so after a rebuild the trunk's retained history does not line up
with the rewinds the startup recheck asks for. On the third restart the rewind did **not** fail
closed. It produced a digest (`ee1cc7aa…`) that does not meet the target, and that was reported as
corruption.

That is the part worth fixing. `RecheckRecentBlockProofs()` runs its pure header check first, so
`header.nBits == expected.nBits` was already established; the *digest* is what came out wrong,
which means the replay ran against the wrong parent state. A rewind that silently lands on the
wrong state and returns a confident answer is exactly what the cannot-tell taxonomy exists to
prevent, and here it leaked past it — turning a healthy chain into an abort telling the operator
to reindex, which is what put it in this state.

Blocks `wallet_basic.py`. Suspected wherever a test reindexes and then restarts; several category-I
entries in the functional tracker restart nodes and are worth re-reading against this.

**A candidate mechanism, and the probe that failed to confirm it (2026-08-05).** Two facts fit
together suspiciously well. First, `CtamChainRebuild::CommitSegment` commits once per *segment*, at
the segment's last height (`src/crypto/ctam_client.cpp`) — hence "218 block id(s) … in 55 trunk
commit(s)" — so after a reindex the rewind journal holds entries at **sparse** heights, roughly
every fourth. Second, CTAM computes `steps = tip_height - back_to_height`
(`ctam/src/state/machine.rs:1400`, still so in 0.7.0) and pops that many entries, which assumes
**one commit == +1 height**. [`spec/08-genesis-and-height-zero.md`](spec/08-genesis-and-height-zero.md)
§1 already states the requirement — *"BNG must commit dense, consecutive heights"* — and notes that
nothing enforces it. A rebuild appears to violate exactly that, and the symptom CTAM produces when
it is violated is `HistoryMismatch`, which is precisely the `409 rewind-history-mismatch` observed
here.

**It does not reproduce minimally.** A probe that mines 218 blocks, reindexes, and then restarts
three times ordinarily **passes** — at 30 blocks and at 218. So reindex-then-restart alone is not
sufficient, and the hypothesis is unconfirmed rather than established. Either it is wrong, or
`wallet_basic` supplies a further condition the probe does not (wallet activity, its specific
restart arguments, or the particular heights `RecheckRecentBlockProofs` selects). Recorded because
the two underlying facts are verified and the coincidence is worth someone's next hour — not
because the conclusion is earned.
Related: **O-06**, **O-07** (the rebuild itself). One suspect is gone: the rebuild used to leave
16-block operands, so a rewind target inside one had no entry to name. Every committed block now
has its own operand (**X-10**), which does not by itself explain the failure but removes the
readiest explanation for it.
*Done when:* a reindexed node restarts cleanly, and a rewind that cannot reach the requested parent
state reports cannot-tell rather than deriving a digest from whatever state it landed on.

### O-10 `submitheader` on a just-mined block has no verification lineage
Three functional tests now fail on one message, and it is not a fixture:

```
ctam-state-mismatch: CTAM has no retained verification lineage
                     for the requested header parent (-25)
```

Two distinct parent situations produce it:

- **Parent is the active tip.** `rpc_blockchain` (`_test_verificationprogress`) and
  `rpc_getblockstats` both do `generateblock(..., submit=False)` and then `submitheader()`. The
  node mined that header itself moments earlier, through its own CTAM daemon, and its parent is
  the current tip — the cheapest state CTAM can be asked for. Something about mining a block
  without submitting it leaves the verification path unable to find the lineage it just used.
- **Parent is genesis.** `ctam_mining_flows`'s fast-forward commits the trunk to a block and then
  submits that block to a second node; the first `submitblock` (height 1, parent genesis) fails.
  That half is **fixed by committing genesis** ([`spec/08`](spec/08-genesis-and-height-zero.md) §4):
  height 0 is a named checkpoint like every other, so the parent state has an identity to point at
  and the rewind guards no longer refuse it. Confirm on the next functional run.

The first situation is unexplained, and it is the one that says a node cannot verify a header it
has just produced.
*Done when:* `submitheader` accepts a header the same node just mined, and the two situations above
are distinguished in the error rather than sharing one message.

### O-11 Verify a header by connecting it
`GetPowHash` becomes `POST /blocks/connect` with lineage repair on `parent-not-connected`; the
branch cache, the retry on `TRUNK_MOVED`, and the rewind and clone paths go. Step 4 of [`architecture/17-ctam-1-client.md`](architecture/17-ctam-1-client.md).

### O-12 Mine by nonce ranges
`SolveHeader` and `bitcoin-util grind` become a loop of `POST /mine` ranges, then a connect; the
job calls and `EnsureCtamProducerReady` go. Step 4 of [`architecture/17-ctam-1-client.md`](architecture/17-ctam-1-client.md).

### O-13 Start by connecting what the CTAM server lacks
`EnsureCtamAlignedTo` becomes: from the highest tip of `GET /blocks` on the active chain, connect
every header after it. The chain-following hooks, the trunk mutex and `g_ctam_tip_generation` go.
Step 4 of [`architecture/17-ctam-1-client.md`](architecture/17-ctam-1-client.md).

## L — Locking

Ids preserved from the 2026-08-03 review. **No code has changed for any of these.** L1–L3 are
correctness, not performance. Full analysis: [`architecture/14-locking.md`](architecture/14-locking.md).

### L-01 Cheap mutators take the generation mutex
`RewindDisconnectedBlock`, `CommitReorgPivot`, `RepairActiveTip` and `CommitConnectedBlock`'s dirty
path are O(1) trunk moves. Give them the `cs_main` → generation → trunk order the steady-state
commit already uses. Two mutators already do it right and are the proof the fix works.
*Done when:* a test moves the trunk on the validation-interface thread during a header batch and no
`TRUNK_MOVED` is produced.

### L-02 Fail fast during long realignments
`EnsureAlignedTo`, `EnsureProducerReady`'s reconcile and `-ctamverifychain` are `O(chain)` and must
**not** take the generation mutex — `cs_main` would sit behind a full replay. Set a *realigning*
flag; hashing checks it before any REST call and returns `BRANCH_STATE_MISMATCH`. Cheaper than
today, where the same case costs a round-trip and gets a 409.

### L-03 Make a surviving `TRUNK_MOVED` loud
After L-01 and L-02 it can only mean an external writer or a daemon restart. Log at warning with the
endpoint.

### L-04 Write the operator rule down
One daemon per node, one controller per daemon. Already true in
`test/ctam/ctam_server_bootstrap.py`, never stated for operators — and an operator's `curl` against
a live node's daemon is indistinguishable from the race L-01 removes.

### L-05 Record the W4 verdict
Either hoist the CTAM round-trip out of the `cs_main` path or write down that it stays and why.
Open since the mechanics landed. Note that L-01 weakens one argument against hoisting: it makes the
"a commit cannot clear the retained lineage mid-batch" gate explicit in the generation mutex instead
of implicit in `cs_main`'s batch scope.
*Done when:* a dead daemon cannot stall block processing longer than the configured timeout, and the
verdict is on paper either way.

### L-06 Annotate the verify path
`CtamMiningBackend` carries no Clang thread-safety annotations at all — that is how it drifted while
`ctam_sync.h` stayed disciplined.

### L-07 Measure before touching lock *scope*
Nothing in any of these documents is a measurement. The earlier "this round-trip caused RPC
timeouts" claim was asserted and retracted.

### L-08 Re-check the tooling's false positives
~30 "LOCKS_EXCLUDED reachable from a lock scope" hits; the scripts are scope-unaware and every hit
inspected so far was a false positive. Needs `clang-query`. Low priority; the manual walk was done.

## P — P2P and anti-DoS

### P-01 Reachable `assert(pindexLast)` on a CTAM cannot-tell
`ProcessHeadersMessage`: the `return` sits inside `if (state.IsInvalid())`, but
`ContextualCheckBlockHeader` maps `BRANCH_STATE_MISMATCH` / `TRUNK_MOVED` / `BACKEND_UNAVAILABLE` to
`state.Error()`, so `IsInvalid()` is false and control falls through. `ProcessNewBlockHeaders` only
writes `*ppindex` for accepted headers, so a cannot-tell on the **first** header of a batch leaves
`pindexLast == nullptr` at the assert. **A daemon that is down plus one HEADERS message is enough.**
Core never reaches this state. Likely fix: return unconditionally when the batch was not processed,
logging the cannot-tell and dropping the batch without touching the peer — the same policy as the
untrusted case. Reasoned from code, not run.

### P-02 The memory dial is unconstrained during presync
`PermittedDifficultyTransition` bounds `nBits` only. Nothing in presync looks at
`nMajorWorkCtxSize`: any value in the `uint16_t` range, at any height, with any step. Bounded at
2³⁶ by the consensus maximum and backstopped by `bad-ctam-major` in REDOWNLOAD, so this is cost, not
soundness — **but chainwork now prices the memory dial**, so each `+1` of an entirely unchecked
field doubles that header's contribution to the accumulator.
*Decide:* add a `{-1,0,+1}`-per-period memory transition rule to presync, or declare the REDOWNLOAD
backstop sufficient and write that down.

### P-03 Presync throws away the data needed to derive the real schedule
Two small, bounded, chain-length-independent additions — an 11-entry timestamp ring for the median,
and one saved timestamp per retarget window — let presync compute the **exact** `WorkRequirements`
for every height in the stream from a `chain_start` we already trust. Strictly stronger than the
coarse 4× bound, with no CTAM involvement. Worth doing regardless of P-04. It caps what a fabricated
chain may *claim*; it does not prove work was done.

### P-04 PRESYNC work gate: go / no-go
The real gate is **not** a cost measurement. It is that a single CTAM branch inherits its context
size at creation and cannot replay across a context-size transition — and a presync chain is long by
definition while the memory dial moves every other week. The answer is a segmentation design or
nothing. Settle this before writing any presync verification.

### P-05 Fast-forward instance bundle
Seeding, admission policy, adopting a winning instance's state, and lock discipline. **Conditional
on P-04** — if the PRESYNC work gate is not pursued, all of it dissolves, because every other
imagined consumer is already served by existing machinery or occurs only under majority hashpower.
Recorded decision: if it proceeds, it proceeds *with* an admission policy. An unbounded manager is a
cheaper DoS surface than the one it defends against.

### P-06 Two `fCheckPOW` parameters, one dead and one live
`CheckBlockHeader`'s is unnamed and unused (BNG does no PoW there); `ContextualCheckBlockHeader`'s
still gates the CTAM call. Rename or drop the dead one.

### P-07 Does the claimed-height prefilter earn its complexity?
`GetClaimedPeriodWorkRequirementsForHeaderBatch` needs an unconnectable batch whose claimed first
height lands strictly inside the active tip's current period — a narrow window. **And the identity
change may have removed its reason to exist**: with each header indexed before the next is hashed,
the parent is always present, so the batch prefilter existed to get a tuple *without* a parent.
Measure how often it fires before treating it as a real anti-DoS layer, and decide whether to keep
it at all.

### P-08 Should the CTAM replay move into the early gate?
Currently it stays in `ContextualCheckBlockHeader`, after the pure tuple prefilter. **Do not assume
2000 daemon round-trips are prohibitive** — that claim has never been benchmarked, BNG already pays
one round-trip per accepted header, and a retained lineage chained with `clone_from` is not 2000
independent setups. If it ever moves, the result must stay tri-state.

## T — Tests and harness

### T-01 The functional suite has not been re-run since the header change
Cached functional datadirs and persisted CTAM state directories are invalidated by the header
change and must be dropped first, or the run means nothing. Depends on H-03.

### T-02 Chainwork unit assertions invalidated by pricing both dials
`src/test/pow_tests.cpp:188` asserts equal work at unequal context size — now false by design.
`:197-203` ("lower memory, more work wins") needs its `nBits` gap widened so it still dominates
after the memory shift. The property being pinned — selection reads `nChainWork` and never CTAM — is
unchanged.

### T-03 Reorg scenario 6 asserts the retired chainwork rule
[`tests/06-reorg-ctx-cross-branch-rejection-test.md`](tests/06-reorg-ctx-cross-branch-rejection-test.md)
asserts chainwork stays `nBits`-only. Rewrite it to assert the doubling.

### T-04 `feature_dual_pow.py` phase C can now observe chainwork accrual
A memory step changes the accrual rate, which was unobservable under the old rule. Assert it.

### T-05 No negative-direction coverage for `-ctamverifychain`
No test forces a divergence and observes `DIVERGED`, because nothing in the CTAM surface lets a test
perturb trunk bits. The positive demonstration is also 28 regtest blocks, not scale.

### T-06 Reconcile the scenario status columns
[`tests/README.md`](tests/README.md) marks all seven reorg scenarios "Not implemented"; the
completion record claims them covered across `pow_tests.cpp`, `feature_dual_pow.py` and
`ctam_node_isolation.py`. One of the two is wrong. Resolve per scenario, then delete the status
column — coverage belongs against the scenario, not in a second table.

### T-07 `wallet_tests` CTAM timeout flake
Passes standalone; intermittently exceeds the 5 s client timeout near the tail of a full `ctest`
run. Consistent with the shared daemon or the machine stalling under sustained load, not test logic.
Candidates: raise the timeout for the test run, or classify as environmental.

### T-08 Confirm the regtest bech32 HRP fix
[`tests/fixes/functional.md`](tests/fixes/functional.md) records it open; the completion record
marks it done with a framework regression pinning the HRP and round-trip. Confirm and close one of
them.

### T-09 Unit coverage for the chain-rebuild procedure — **done**
`src/test/bng/ctam_chain_rebuild_tests.cpp`, six cases, written before the functional side was
touched and passing without any functional test being edited. The load-bearing one is
`rebuild_converges_with_fast_forward`: a run that derives each id as it goes reaches the same trunk
as a `ReplayAndCommitRun` handed those ids — compared by what the trunk *computes* for a probe
message, not by the labels it reports.
The rest pin the session's contract: a discarded block does not move the tip; an abandoned session
commits nothing; a base the trunk is not on is refused; a height gap is refused; a marked epoch
boundary closes its segment.

### T-10 No unit coverage of a context-size transition inside a rebuild
[`architecture/15-chain-rebuild.md`](architecture/15-chain-rebuild.md) §3 requires a segment to be
context-homogeneous, and `CtamChainRebuild::Advance` implements that — commit, resize, continue.
T-09's suite exercises the epoch-boundary half of that rule but not the resize half, because a
resize at the daemon's minimum context doubles a ≥128 MiB allocation and the case is slow rather
than hard.
*Done when:* a rebuild crossing a context-size change is pinned in the C++ suite, or the cost of
doing so is measured and the case is deliberately left to the functional suite.

### T-11 Re-audit the functional suite against `trunk_hash`
Every verdict in [`tests/functional-suite-tracker.md`](tests/functional-suite-tracker.md) involving
a restart, reindex, rewind or regenerated fixture was reached with no way to observe *which trunk
state* a digest was computed against, so "stale fixture" and "the node drove CTAM into the wrong
state" were indistinguishable and the cheaper story was always available. Method, priority order
and the falsification criteria are in
[`tests/trunk-hash-test-reaudit.md`](tests/trunk-hash-test-reaudit.md). Highest-value single
experiment: compare per-height `trunk_hash` across a reindex — if it diverges, `CtamChainRebuild`
is self-consistent but wrong, and the category-G tests that now pass are defending it.
*Done when:* the framework carries `compute_ctam_s0()`, `TestNode.ctam_trunk_hash()` and the
fixture-regeneration guard, and §3 of that document has been walked once with findings folded back
into the tracker.

### T-12 A known-failing test that starts passing produces no signal
`test_runner.py` has no exclusion list; the tracker's "open" rows are markdown, not machinery. So a
fix elsewhere that repairs one of the 13 category-I tests is invisible, and a known-failing test
can be "fixed" by regenerating its fixture with nothing to object.
*Done when:* the runner consults a test→category map and reports `EXPECTED FAIL` and, crucially,
`UNEXPECTED PASS`.

### T-13 The functional suite against the CTAM server 1.0
Rewritten per ctam's CTAM-0009 test plan, with bng-proto's tests mapped in [`architecture/17-ctam-1-client.md`](architecture/17-ctam-1-client.md). The first full run
is recorded and closes T-01. Step 6.

## D — Documentation

### D-01 Cross-reference sweep after the 2026-08-03 restructure
Files moved into `spec/`, `architecture/`, `rationale/`, `analysis/` and `archive/`. Sweep for links
that still name a pre-restructure path, including from `doc/ctam/`, `doc/bng/consensus-rules.md` and
the diagram decks.

### D-02 `doc/ctam/integration.md` gap analysis is materially wrong
It predates the CTAM 0.5 client port and claims the client still calls the retired
`admin/trunk/rewind`, sends no `expect_height`, and never rewinds in `VerifyHeader` — all three are
false in the tree. Marked stale in-page with the counter-evidence; needs a row-by-row re-walk.

### D-03 Status lines in `doc/ctam/`
The *Today:* notes in `lifecycle.md` and its diagram deck, and the status column in the
orchestration index, predate this work.

### D-04 `doc/ctam/` and `CLAUDE.md` follow ctam 1.0
The 0.7.2 API copy is replaced by ctam 1.0's, the orchestration records are archived, and the
trunk vocabulary in `CLAUDE.md` is retired with the code that used it. Step 7 of [`architecture/17-ctam-1-client.md`](architecture/17-ctam-1-client.md).

---

## Provenance

Every list this file replaced, and where its content went. Old ids remain greppable here.

| Former tracker | Disposition |
|---|---|
| Repository-root `TODO` checkbox tree | Closed items → `ChangeLog.md`; open items → C/H/L/P/T above. `TODO` now links here |
| `TODO` "follow-ups / potential bugs" | → P-01, P-02, P-06, P-07, and the identity divergence note → H-01 |
| `broken_design.md` §1–§4 | §1 → `architecture/14-locking.md`; §2 closed; §3 → `spec/02`; §4 → `spec/03`. Archived |
| `broken_tests.md` | → [`tests/header-change-playbook-aka-broken-tests.md`](tests/header-change-playbook-aka-broken-tests.md) (pattern record) + T-01 |
| `reorg-todo.md` items 1–36, D1–D7 | All closed. Retained as the completion record at [`archive/reorg-todo.md`](archive/reorg-todo.md); decisions → `rationale/decisions.md` |
| `trunk-write-discipline.md` W1–W10 | W1 → O-01; W5 → O-02; W6 → O-03; W9(c)(d) → O-04, O-05; W4 → L-05; rest closed |
| `open-work-items-post-reorg.md` (audit of W1–W10) | Findings folded into O-*/L-05. Archived |
| `unified-pow-check.md` §7 Phases 1–3 | → C-03, H-02, H-03, P-08. Spec content → `spec/02`, `spec/07` |
| `review_locking.md` §6 L1–L8 | → L-01…L-08, ids preserved |
| `fast-forward-vs-rewind…` C1–C6, OP1–OP8 | C1–C3, C6 landed; C4/C5 → P-04, P-05; OP1 → P-04; OP2–OP5, OP7 → P-05; OP6, OP8 closed |
| `add-block-height-into-header.md` Q1–Q4, Phases 0–8 | Q1 closed; Q2 → X-01; Q3 → X-02; Q4 → GIP-0009. Phases → `ChangeLog.md` |
| `pow-retarget-diff-tests.md` §7 Q1–Q8, §5 defects | All resolved or superseded. Retained as history at [`tests/history.md`](tests/history.md) |
| `tests/README.md` status columns | → T-06 |
| `fixes/*.md` status lines | → T-07, T-08 |
| `ChangeLog.md` §10 "deliberately not done" | Both entries closed 2026-08-02; the regtest opt-in is a standing property, not an open item |
