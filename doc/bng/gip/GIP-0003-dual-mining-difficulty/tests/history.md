# Test history — how the GIP-0003 suite got here

> **Working record. Not normative, and not a work list.** Kept because its root-cause chain (§2) is
> genuinely instructive and its resolved questions (§7) are where several standing decisions were
> first argued. Where it conflicts with [`../spec/`](../spec/00-two-dials.md) or
> [`../rationale/decisions.md`](../rationale/decisions.md), those win. One known stale point: §5's
> "needs a consensus-level maximum" and §7 Q1's "no new consensus-level maximum is being added" were
> **both** overtaken on 2026-08-02, when `BNG_MAJOR_WORK_CTX_SIZE_MAX = 63` became a consensus bound
> because it is what bounds the chainwork shift.

Consolidated 2026-07-18. Supersedes `ctam-server-mem-diff-retarget.md`
and `ctam-timed-mining.md`. Covers: what the first GIP-0003 test runs uncovered, the
root-cause chain, the CTAM daemon API findings, the agreed test architecture, and the
open questions that still need answers before implementation continues.

Companions: [energy-vs-mem.md](../spec/00-two-dials.md) (concept),
[ContextualCheckBlockHeader.md](../spec/06-header-validation.md) (validation order),
[plan.md](../rationale/decisions.md) (GIP-0003 delta), [harden-ctam-mining.md](../rationale/2026-07-19-ctam-mandatory.md)
(decision stub: CTAM enforcement is non-optional on every chain).

---

## 1. Decisions locked in so far

1. **Force CTAM everywhere.** No `-ctammining=0` escape hatch on any chain, regtest
   included — one consensus path, no node-local flag that weakens PoW enforcement.
   All nodes require a CTAM backend.
2. **Regtest goes back to frozen difficulty by default.** Restore upstream
   `fPowNoRetargeting = true` so the inherited Bitcoin Core test corpus (1-second
   block stamps, `TestChain100Setup`, ~300 functional tests) is valid again: both
   dials pinned — `nBits` at powLimit, `nMajorWorkCtxSize` at 27.
3. **Retargeting becomes an explicit regtest opt-in**: `RegTestOptions.pow_retargeting`
   behind `-test=powretargeting`, riding the existing hidden, DEBUG_ONLY, regtest-only
   `-test=<option>` mechanism exactly like `enforce_bip94`
   ([`src/kernel/chainparams.cpp:576`](../../../../../src/kernel/chainparams.cpp),
   [`src/chainparams.cpp:48`](../../../../../src/chainparams.cpp),
   [`src/common/args.cpp:722`](../../../../../src/common/args.cpp)). **Implemented
   2026-07-19.** Exactly one functional test passes it.
4. **One dedicated functional test** — `test/functional/feature_dual_pow.py` — owns
   the weekly energy↔memory alternation scenario end-to-end.
5. **One CTAM daemon per node, always.** No node ever shares a daemon process with
   another node. The daemon holds one mutable trunk (`context_size`, the
   `bng_height`/`bng_block_hash` checkpoint, kept branches) with no notion of "whose"
   chain view it reflects; two nodes hitting the same daemon with independent, possibly
   divergent `PostCtaSha256Message`/`CommitBranch` calls is a concurrency model nobody
   has designed or verified. Rather than design commit-ordering semantics for a shared
   daemon, we avoid concurrency at this level entirely: every node gets its own daemon
   (own port, own trunk), matching the isolation multi-node functional tests already
   assume for blockchain state. Resolves open question 5 below. **Decision only —
   not yet implemented**: `ctam_mining_flows.py` currently spawns 3 nodes sharing one
   `-ctamresturl` ([test/functional/ctam_mining_flows.py:114-115,161](../../../../../test/functional/ctam_mining_flows.py)),
   which is now known-divergent from this decision and safe only because no existing
   scenario there makes the nodes' chains diverge. Needs per-node port allocation
   before any multi-node divergent-mining test is written.

## 2. What the first test runs uncovered

Running the CTAM-backed C++ unit suite (live daemon, retargeting regtest params still
in the working tree) produced:

```
miner_tests                 PASS   (stays at ctx 27, uses -ctamtestdiffbits)
txindex_tests               FAIL   CTAM context_size 27 does not match expected context_size 29
blockfilter_index_tests    FAIL   (same)
txvalidationcache_tests    FAIL   (same)
coinstatsindex_tests       FAIL   (same)
blockmanager_tests         FAIL   (same)
validation_block_tests     CRASH  memory access violation at address: 0x18
```

Not a daemon reset bug — `/admin/reset` verifiably yields a clean `context_size 27`.
The block *headers* demanded 29 mid-chain while the daemon stayed at 27.

### Root-cause chain

1. `TestChain100Setup` stamps blocks **1 second apart** from base mock time
   `1598887952` ([`src/test/util/setup_common.cpp:396,418`](../../../../../src/test/util/setup_common.cpp)).
   That spacing is a fossil from upstream Bitcoin Core, where regtest never retargets
   (`fPowNoRetargeting = true`) and timestamps are consensus-decorative; `+1s` exists
   only to keep median-time-past monotone.
2. This branch flipped regtest to `fPowNoRetargeting = false`, so the retarget formula
   suddenly *reads* those timestamps: 1s spacing ≈ "blocks 600× too fast" → maximum
   upward pressure at every boundary.
3. Week parity routed all of that pressure into the **memory** dial:
   `1598887952 − 1598880000 = 7952s` past the regtest epoch → `7952/4800 = week 1`
   (odd) → MEMORY week. Energy (`nBits`) was frozen by the GIP-0003 short-circuit
   ([`src/pow.cpp:72`](../../../../../src/pow.cpp)); `GetNextCtamMajor` did the moving.
4. Height-8 retarget: interval span `time(7) − time(4) = 3s` ≤ timespan/4 → `+2`
   exponent steps → required ctx `27 → 29`
   ([`GetNextCtamMajor`, `src/pow.cpp:107`](../../../../../src/pow.cpp)). The daemon,
   never told to resize, refuses at
   [`src/node/ctam_miner.cpp:73`](../../../../../src/node/ctam_miner.cpp).
5. Left unchecked this is exponential: ctx is a base-2 exponent (`2^ctx` bytes), so
   `+2` per 4 blocks = **memory ×4 every 4 blocks** — 16 MiB → 64 MiB → … → tens of
   GiB within ~20 blocks. Blindly "resize to follow the header" would OOM the daemon.
   Hence decision (2): generic tests must simply not drive memory retargeting.

The retarget *formula* behaved correctly throughout; the inputs were physically absurd.

## 3. CTAM daemon API: resize exists, the caller is missing

Confirmed against the live daemon (v0.2.0) and the CTAM repo:

- **Resize endpoint exists**: `POST /admin/context-size {"context_size": N}` →
  `{"old":27,"new":29}`. Verified non-destructive: `trunk_key`, BNG checkpoint
  (`bng_height`/`bng_block_hash`), and branches survive. Grow seeds new addresses from
  the consensus-blessed `minrndseed.blob`; shrink prunes. Bounds: floor
  `DEFAULT_CONTEXT_SIZE = 27`, ceiling `< 64`. Mode: `synchronous-blocking`.
- **The refusal point**: the daemon's `require_major_context_size` demands the
  request's `context_size_difficulty` exactly equal the live `context_size`; the C++
  side mirrors this in `RequireCtamTrunkState`
  ([`src/node/ctam_miner.cpp:68`](../../../../../src/node/ctam_miner.cpp)) and
  `EnsureReadyForMining` *throws* instead of resizing
  ([`src/crypto/ctam_client.cpp:669`](../../../../../src/crypto/ctam_client.cpp)).
- ~~**The gap is client-side**: no binding for `/admin/context-size`, and no caller
  anywhere maps a header's `nMajorWorkCtxSize` onto a daemon resize.~~ **Closed
  2026-07-19**: `CtamRestClient::AdminResizeContext` binds the endpoint (bounds-checked
  against the consensus floor 27 and the daemon ceiling `MAX_MAJOR_CONTEXT_SIZE = 63`)
  and `CtamRestClient::EnsureContextSize` wraps status-check + resize + re-status.

**Wiring landed 2026-07-19** (node-orchestrated): `SolveHeader` and `VerifyHeader`
call `EnsureContextSize(header.nMajorWorkCtxSize)` before enforcing the trunk-state
precondition ([`src/node/ctam_miner.cpp`](../../../../../src/node/ctam_miner.cpp)),
and the test harness `SyncCtamToActiveChain` reset-and-replay loop resizes per
replayed header as the chain's ctx evolves
([`src/test/util/setup_common.cpp`](../../../../../src/test/util/setup_common.cpp)).
Covered by `ctam_rest_client_tests/admin_context_resize_smoke` (runs unconditionally
as part of the normal cpp-unit-tests ctest pass — see
[fixes/shared-ctam-daemon-provisioning.md](fixes/shared-ctam-daemon-provisioning.md),
the old `-- -ctam=1` opt-in gate is gone): grow 27→29 and shrink back are
non-destructive (trunk key + BNG checkpoint survive), and out-of-bounds requests
throw client-side.

## 4. Test architecture

### Isolation: how exactly one test enables retargeting

Every functional test launches its own `bitcoind` with its own argument list:

```python
class FeatureDualPowTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 1
        self.extra_args = [["-test=powretargeting", ...]]   # only THIS test's node
```

`-test=<option>` is hidden (DEBUG_ONLY) and init errors when it is passed off-regtest;
the option defaults off. The flag lives and dies with the one node this one test
spawns; everything else runs frozen-difficulty regtest.

### Regtest numbers the test choreographs against

| Parameter | Value | Meaning |
|---|---|---|
| `nPowTargetSpacing` | 600s | target block cadence |
| `nPowTargetTimespan` | 2400s | retarget interval = **4 blocks** |
| `dual_pow_week_seconds` | 4800s | one "week" = 2 retarget periods = 8 on-schedule blocks |
| `dual_pow_epoch` | 1598880000 | regtest genesis time; week 0 = energy |

A retarget fires when the next height is a multiple of 4; which dial moves is chosen
by the week the **parent block's median-time-past** falls in (anti-gaming: the
candidate's own timestamp cannot pick its week).

### Cadence choreography (`setmocktime` per block, no wall-clock waiting)

- **Phase A — energy week, rising hashrate.** Stamp blocks ~150s apart just past the
  epoch. Each 4-block boundary measures ~600s ≈ timespan/4 → clamp floor → `nBits`
  tightens 4× per retarget. Assert: `bits` strictly tightening,
  `major_work_ctx_size == 27` throughout. The 150s figure satisfies two constraints:
  under 2×spacing (never trips the testnet min-difficulty rule, which only matters in
  energy weeks) and keeps the phase inside week 0's 4800s budget.
- **Phase B — cross into the memory week.** Jump stamps past `epoch + 4800`, then mine
  filler blocks until the parent **MTP** (median of last 11 — lags the tip ~6 blocks)
  itself crosses the boundary. The big time-jump is safe: in memory weeks the GIP-0003
  freeze returns the parent's `nBits` *before* the min-difficulty branch is reachable,
  so frozen-bits assertions can't be polluted.
- **Phase C — memory week, rising hashrate.** Fast cadence again; boundaries now route
  into `GetNextCtamMajor`: span ≤ timespan/4 → `+1` exponent step → ctx 27→28 (→29
  for a second boundary — bounded, no OOM concern). Assert: `major_work_ctx_size`
  climbs, `bits` frozen at Phase A's final value.
  *Note:* the code still emits `+2` here until [`reorg-todo.md`](../archive/reorg-todo.md) item 36 lands;
  the test's expected values change with it.

**Landed 2026-07-19**: `test/functional/feature_dual_pow.py` was rewritten to this
three-act structure. It subclasses `CtamMiningFlowsTest` for the daemon lifecycle
(external daemon reuse or spawn-from-repo, reset before/after), runs the single
node with `-test=powretargeting`, and mines through the CTAM harness. Registered in
`test_runner.py` (`EXTENDED_SCRIPTS`, next to `ctam_mining_flows.py`). Verified
against the live daemon: Phase A tightened bits `207fffff -> 2007ffff` with ctx
pinned at 27; Phase C climbed ctx `27 -> 30` with bits frozen, and the daemon's
`context_size`/trunk checkpoint tracked the tip — the end-to-end consensus-driven
resize through `SolveHeader`/`VerifyHeader`.

### Forced build order

Phase C is *the* consumer of the resize orchestration — the moment consensus demands
ctx 29, the node must resize the daemon before solving, or we reproduce the `27 vs 29`
refusal verbatim. Phases A/B work at ctx 27 today. Hence:

1. ~~`RegTestOptions.pow_retargeting` flag (+ regtest back to frozen default)~~ —
   **done 2026-07-19** as `-test=powretargeting`; the previously failing unit suites
   (incl. the `validation_block_tests` segfault, which turned out to be
   retargeting-induced) pass again against a live daemon at ctx 27;
2. ~~`AdminResizeContext` binding in `CtamRestClient` + resize orchestration in
   `SolveHeader`/`VerifyHeader`/`SyncCtamToActiveChain`~~ — **done 2026-07-19**
   (see §3); Phase C of `feature_dual_pow.py` remains the end-to-end consumer that
   exercises a consensus-driven resize through `SolveHeader`;
3. ~~retune `feature_dual_pow.py`, register in `test_runner.py`~~ — **done
   2026-07-19** (rewritten on the `CtamMiningFlowsTest` harness; registered in
   `EXTENDED_SCRIPTS`; passes against a live daemon, ctx followed 27 -> 30);
4. ~~then the force-CTAM cleanup (drop `-ctammining` + stateless SHA256d
   fallback)~~ — **done 2026-07-19** (see
   [harden-ctam-mining.md](../rationale/2026-07-19-ctam-mandatory.md); the C++ suite now requires a
   live daemon; `pow_tests` retuned for frozen-default regtest, tracked in
   `/borken_tests.md`).

## 5. Related defects (tracked, not yet fixed)

- **Consensus/daemon ceiling mismatch**: `GetNextCtamMajor` clamps to
  `uint16_t` max = 65535 ([`src/pow.cpp:135`](../../../../../src/pow.cpp)) but the
  daemon's ceiling is `< 64`. Consensus can demand a context CTAM cannot build. Needs
  a consensus-level maximum. Production-relevant regardless of test timing.
- **`validation_block_tests` segfault under CTAM**:
  `processnewblock_signals_ordering` dies with a near-null dereference
  (`memory access violation at address: 0x18`) instead of a context-size error.
  Un-root-caused; on the force-CTAM critical path.

## 6. Reproduction (pre-fix)

```sh
# with a CTAM daemon on 127.0.0.1:8080 and the working-tree (retargeting) regtest params
curl -s -X POST http://127.0.0.1:8080/admin/reset \
  -H 'content-type: application/json' \
  -d '{"context_size":27,"bng_height":null,"bng_block_hash":null}'
./build_all_test/bin/test_bitcoin --run_test=txindex_tests
# => fatal error: CTAM context_size 27 does not match expected context_size 29

# resize primitive, verified non-destructive:
curl -s -X POST http://127.0.0.1:8080/admin/context-size \
  -H 'content-type: application/json' -d '{"context_size":29}'
# => {"old":27,"new":29}   (trunk_key / bng checkpoint / branches preserved)
```

## 7. Open questions & resolutions

1. **Consensus ceiling for `nMajorWorkCtxSize`.** *Resolved 2026-07-20*: not worth
   pinning down precisely. The long-run hardware/memory envelope is genuinely
   open-ended — we don't know how many years out or how much state the project will
   need, and at these context sizes (`2^N` bytes) the resulting difficulty is already
   so high it doesn't matter exactly where the ceiling sits; a specific number like 40
   or 48 would just be a guess to revisit later for no real benefit. No new
   consensus-level maximum is being added in `GetNextCtamMajor`/`CheckBlockHeader`;
   the daemon's existing ceiling (`< 64`, `MAX_MAJOR_CONTEXT_SIZE = 63`) remains the
   practical bound for the working chain. What *does* matter: tests exist to check
   logic, not to burn memory, so they must stay deliberately low — Phase C of
   `feature_dual_pow.py` only exercises ctx 27→30, nowhere near the ceiling, and that
   stays the pattern for future tests.
2. **Resize semantics under load.** *Resolved 2026-07-20; the mechanism was reversed by
   CTAM 0.5.0 — see [plan.md §5.5](../rationale/decisions.md), which is the decision of record.* Resize no
   longer cancels in-flight jobs for you; it fails closed with `409 mining-job-running`,
   because the worker holds its base branch outside the branch map. **BNG cancels
   explicitly instead**, and not as an epoch special case: any tip movement stops the
   job, sets the new difficulty, resizes if it changed, and starts a fresh job. A resize
   is only ever needed because the tip moved, so a job in the way is already mining a
   dead block. The paragraph below is retained for the latency finding, which still
   holds; its cancellation mechanism does not.

   `/admin/context-size` is
   blocking on both sides of the wire — the daemon takes a lock for the duration of
   the resize, and the client call blocks until it releases. ~~The node does not need
   to separately "drain" jobs first: issuing the resize call is itself what
   invalidates any in-flight mining jobs — once the resize starts (lock acquired),
   all parallel jobs against that daemon are canceled, full stop, rather than left
   to race against a context size that's changing under them.~~ This is only sound
   because of decision 5 (§1): one CTAM daemon per node, never shared, so "cancel
   every outstanding job on this daemon" and "cancel every outstanding job for this
   node" are the same statement — there is no other node's work to disturb. If daemon
   sharing across nodes is ever introduced, this needs revisiting; not in scope now.
   Latency: expected in the seconds even at GiB-scale context sizes, which is
   negligible against the 600s (10-minute) block target spacing — blocking mine/verify
   on it is acceptable.
3. **Shrink policy.** *Resolved 2026-07-20; superseded 2026-07-28 by
   [plan.md §5.4](../rationale/decisions.md), which is the decision of record:*

   > BNG's entire responsibility is to make the call, proactively, at the memory-week
   > boundary — the same `POST /admin/context-size` / `EnsureContextSize` path as growth,
   > before the epoch's first block is hashed. Up and down are one code path. Shrink is a
   > soft release: the logical limit drops immediately, physical memory returns later on
   > CTAM's schedule (journal eviction, branch deletion, commit cleanup, reset). BNG never
   > waits on, polls, or asserts on reclamation — `backing_context_size` above the live size
   > is the contract working, not a leak. The floor is absolute: never below 27, a would-be
   > step under it carries 27 forward, that memory week adjusts nothing, and the boundary is
   > not handed to the energy dial.

   The 2026-07-20 conclusion — *how* memory is freed is the daemon's, not the node's — still
   holds. Two clauses of its reasoning do not, and are **withdrawn**:

   - *"the address space is effectively nested, so a later grow-back doesn't need to
     regenerate what a shrink already preserved underneath"* — no. Grow-then-shrink-back does
     not round-trip; a later grow refills from `minrndseed.blob`
     ([OUC-005](../../../../ctam/orchestration/OUC-005-context-resize-and-stale-work/README.md)).
     Replay order is therefore consensus-relevant: apply each epoch's size in chain order.
   - *"whether shrinking loses state needed to re-verify older, larger-ctx blocks … is the
     daemon's problem"* — answered rather than delegated. Branches keep their own
     `context_size` and mixed-size rewind returns a branch at the historical size, so an
     abandoned branch is re-verified at its own size. The node's part is to trust
     `/status.rewind_usable_depth` and fall back to reset + ordered replay when the history
     is genuinely gone.

4. **Verify-time resize on historical/reorged headers.** *Resolved 2026-07-28 — the
   premise is gone. There is no verify-time resize.* Verification never touches the live
   trunk size. A branch owns its `context_size`, and mixed-size rewind returns a branch at
   the historical size, so BNG rewinds and hashes there; it *asserts* the sizes and CTAM
   derives them from the journal
   ([OUC-005](../../../../ctam/orchestration/OUC-005-context-resize-and-stale-work/README.md)).
   Nothing thrashes, because the resize-per-verify this question worried about never runs.
   Memory returns at the same point as everywhere else — when the journal entry or branch
   holding the suffix is freed, not when a header is verified (§5.4 of [plan.md](../rationale/decisions.md)).

   The one path that does apply sizes per epoch is a **full revalidation from a zero CTAM
   state**: reindex, or a reconciliation that finds the journal cannot reach the fork
   point. Reset to the floor, then fast-forward applying each epoch's transition in chain
   order. Worst case, straightforward, and triggered by the same operations Bitcoin Core
   already has.

   Consequence for the code: `VerifyHeader`'s `EnsureContextSize` call
   ([`src/node/ctam_miner.cpp:299`](../../../../../src/node/ctam_miner.cpp)) is **wrong**,
   not merely slow — it resizes shared live state to answer a question about one header.
   Item 10 in [`reorg-todo.md`](../archive/reorg-todo.md) replaces it with verify-off-the-tip on a
   branch. The daemon-side "optimization space" previously sketched here is deleted with
   its premise; the withdrawn nested-address-space claim it relied on is covered in
   question 3 above.
5. **Multi-node functional tests.** *Resolved 2026-07-20*: one daemon per node,
   always — see decision 5 in §1. No commit-ordering semantics for a shared daemon
   will be designed; concurrency at this level is avoided outright. **Implemented
   2026-07-20**: `test_framework.py` now auto-provisions one CTAM daemon per node by
   default via `test/ctam/ctam_server_bootstrap.py` — see
   [fixes/shared-ctam-daemon-provisioning.md](fixes/shared-ctam-daemon-provisioning.md).
   `ctam_mining_flows.py` remains the one deliberate exception, still spawning 3 nodes
   against one shared daemon URL, because it specifically tests CTAM lifecycle
   semantics that assume a shared daemon; a future multi-node divergent-mining test
   (e.g. a reorg test where two nodes mine competing branches) should use the
   framework's default per-node provisioning instead of that test's pattern.
6. **Per-test daemon hygiene.** *Resolved 2026-07-20*: not required as long as each
   test calls `admin/reset` before starting — moot in practice now that each node gets
   its own freshly-spawned daemon by default (see question 5 above and
   [fixes/shared-ctam-daemon-provisioning.md](fixes/shared-ctam-daemon-provisioning.md)),
   so there's no other test's context size/trunk left to contaminate.
7. **`TestChain100Setup` timestamps.** *Resolved 2026-07-20*: leave the default
   untouched. `TestChain100Setup`'s 1s fossil spacing stays as-is for the frozen-regtest
   default (decision 2, §1) — that's the vast majority of tests, they never read
   timestamps for retargeting, and matching upstream there means zero churn.
   Retiming only matters for the tests that explicitly opt into
   `-test=powretargeting` (decision 3/8) — i.e. the dual-difficulty and reorg
   scenarios under [`tests/`](.) (`01-retarget-energy-adjustment-test.md` through
   `06-retarget-clamp-math-mirror-test.md`, and the `0X-reorg-*` series covering
   reorgs under both the major/memory (`nMajorWorkCtxSize`) and energy (`nBits`)
   dials). Those tests are the ones that actually need spacing tuned around
   `nPowTargetSpacing` (per the Phase A/B/C choreography in §4) — and for them,
   diverging from upstream's 1s convention doesn't matter: upstream compatibility is
   only a concern for the tests that stay frozen and inherited, not for BNG-specific
   retargeting scenarios that don't exist upstream at all.
8. **Flag name.** *Resolved 2026-07-19*: upstream style — `-test=powretargeting` via
   the existing `-test=<option>` mechanism (`TEST_OPTIONS_DOC` + `HasTestOption`), no
   standalone arg. It flips both dials together (single `fPowNoRetargeting`), never
   independently.
