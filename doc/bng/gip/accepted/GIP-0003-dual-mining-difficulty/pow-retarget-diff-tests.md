# Testing the GIP-0003 dual-difficulty retarget (pow-retarget-diff)

Working record, consolidated 2026-07-18. Supersedes `ctam-server-mem-diff-retarget.md`
and `ctam-timed-mining.md`. Covers: what the first GIP-0003 test runs uncovered, the
root-cause chain, the CTAM daemon API findings, the agreed test architecture, and the
open questions that still need answers before implementation continues.

Companions: [energy-vs-mem.md](energy-vs-mem.md) (concept),
[ContextualCheckBlockHeader.md](ContextualCheckBlockHeader.md) (validation order),
[plan.md](plan.md) (GIP-0003 delta), [harden-ctam-mining.md](harden-ctam-mining.md)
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
Covered by `ctam_rest_client_tests/admin_context_resize_smoke` (live-daemon gated,
`-- -ctam=1`): grow 27→29 and shrink back are non-destructive (trunk key + BNG
checkpoint survive), and out-of-bounds requests throw client-side.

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
  into `GetNextCtamMajor`: span ≤ timespan/4 → `+2` exponent steps → ctx 27→29 (→31
  for a second boundary — bounded, no OOM concern). Assert: `major_work_ctx_size`
  climbs, `bits` frozen at Phase A's final value.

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
   [harden-ctam-mining.md](harden-ctam-mining.md); the C++ suite now requires a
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

## 7. Open questions — feedback needed

1. **Consensus ceiling for `nMajorWorkCtxSize`.** What maximum should consensus
   enforce? The daemon caps at `< 64`, but 2^63 bytes is physically meaningless — a
   deliberate consensus max (e.g. 40? 48?) should be chosen and enforced in
   `GetNextCtamMajor`/`CheckBlockHeader` rather than inheriting the uint16 clamp.
   What's the intended long-run memory envelope?
2. **Resize semantics under load.** `/admin/context-size` is `synchronous-blocking`.
   Is it safe/defined while a mining job is running or branches are outstanding?
   Should the node stop jobs before resizing? At production sizes (GiB+), what is the
   expected resize latency, and is blocking mine/verify on it acceptable?
3. **Shrink policy.** Memory retargets can go down (−1/−2 steps, floor 27). Should the
   node eagerly shrink the daemon on downward retargets, or lazily stay large (faster,
   more RAM)? Does shrink lose any state needed to re-verify recent blocks at their
   *older, larger* ctx during reorgs?
4. **Verify-time resize on historical/reorged headers.** `VerifyHeader` replays a
   digest at the header's ctx. During reorgs or header-first sync, consecutive
   verifications may demand alternating ctx values — resize thrash. Is
   resize-per-verify acceptable, or does the daemon need a verify mode decoupled from
   the live trunk context?
5. **Multi-node functional tests.** All nodes in a functional test currently share one
   daemon URL (`ctam_mining_flows.py`, 3 nodes). With per-node trunk checkpoints that
   already looks fragile; with dynamic ctx it gets worse. Do we need one daemon per
   node (port allocation in the framework), or is a shared daemon with strict
   commit-ordering the intended model?
6. **Per-test daemon hygiene.** Once the C++ suite requires a live daemon
   (force-CTAM), should `run-all-tests.sh` own the daemon lifecycle (spawn/reset per
   suite or per test) so tests can't contaminate each other's context size/trunk?
7. **`TestChain100Setup` timestamps.** With regtest frozen again the 1s fossil spacing
   is harmless. Retune to `+nPowTargetSpacing` anyway as hygiene (and to keep the
   option of enabling retargeting in unit tests later), or leave untouched to minimize
   churn against upstream?
8. **Flag name.** *Resolved 2026-07-19*: upstream style — `-test=powretargeting` via
   the existing `-test=<option>` mechanism (`TEST_OPTIONS_DOC` + `HasTestOption`), no
   standalone arg. It flips both dials together (single `fPowNoRetargeting`), never
   independently.
