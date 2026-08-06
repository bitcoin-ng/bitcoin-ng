# Functional suite tracker — post-`GetPowHash()` block-id change

Working tracker for `./run-all-tests.sh functional-python-tests` after block id became the
CTA-SHA256 digest (`spec/03-block-identity.md`). The C++ suite is 159/161 — everything but
`validation_chainstate_tests` and `validation_chainstatemanager_tests`, both on the same
assumeutxo snapshot-hash mismatch as category **H**; this file tracks the Python functional suite
from its first post-change run.

Companion to [`header-change-playbook-aka-broken-tests.md`](header-change-playbook-aka-broken-tests.md),
which holds the durable *patterns*. This file holds the *per-test state* and the fix log.

> **Read [`trunk-hash-test-reaudit.md`](trunk-hash-test-reaudit.md) before acting on any row in
> this file that involves a restart, a reindex, a rewind, or a regenerated fixture.** Every verdict
> below was reached without any way to observe *which trunk state* a digest was computed against —
> CTAM had no state identity until 0.7.0 — so "stale fixture" and "the node drove CTAM into the
> wrong state" produced identical symptoms, and the cheaper story was always available. Category
> **S** is the proof that at least one of those is a real node bug. The companion document says
> which verdicts are suspect, what to assert instead, and in what order.

---

## How to run it

```sh
pkill -f "target/[a-z]*/ctam --serve rest"      # see category E
pkill -f "bitcoind -datadir=/var/folders"
caffeinate -dimsu ./run-all-tests.sh functional-python-tests
```

**Do not add `--jobs N`.** The runner defaults to sequential now, deliberately — see "Scheduling"
below. Adding it back is how a run produces a large, convincing and entirely spurious failure
list.

`caffeinate` is not optional. An idle Mac sleeping mid-suite is indistinguishable from a hang —
see the playbook's "Note on running the suite"; the same applies here, and the functional suite
is longer than the C++ one.

The suite is slow for the same reason the C++ suite is: every block is mined through a CTAM
daemon, and in `CTAM_SERVER_MODE=auto` there is one daemon per node. Cost tracks blocks mined,
not Python executed.

### Scheduling: sequential by default, time-boxed per test

Two properties of this suite that upstream's runner does not assume:

- **Every node owns a CTAM daemon holding retained overlay state.** N tests in parallel multiply
  resident memory by N. Measured: CTAM daemons peaked at **904 MB** for a single test invocation;
  at `--jobs 6` that is ~5 GB of daemons alone, which is enough memory pressure on a workstation
  to start killing applications. The C++ suite found the same thing from the other side —
  concurrent `ctest` runs against CTAM yield failures that have nothing to do with the code.
  `test_runner.py` therefore defaults `--jobs` to **1**.
- **A stalled functional test does not fail.** It sits in whatever `wait_until` it is in, and
  several carry timeouts of 960s. `--test-timeout` (default **600s**) kills it, reports it as
  failed, and `pkill -f <testdir>` reaps the bitcoinds and CTAM daemons it never got to shut down
  — otherwise one staller leaves its processes holding memory for the rest of the run and every
  later failure becomes contention.

`PARALLEL_SAFE_SCRIPTS` in `test_runner.py` lists tests that may share the machine; everything
else runs alone, including anything unmeasured. Membership is **measured, not guessed**: a test is
listed if it has been observed finishing in under 20 seconds. Duration is a proxy for CTAM
footprint and a decent one — a test that finishes quickly has not mined much, so its daemons'
`committed_branch_stack` stays short and their memory with it. Re-derive it from a run's durations
rather than editing by hand:

```sh
# for each 'N/M - <test> passed, Duration: S s' line in a run log, list < 20s
```

**Caveat on the current list.** It was derived partly from run-3 durations, which were measured at
`--jobs 6` and are therefore inflated by contention; `max()` across runs was used, which biases
toward sequential. Safe, probably over-conservative. Re-derive from a clean sequential run.

---

## Loop protocol

The remaining failures are being worked through in a self-paced loop. One iteration is one
cause, not one test, and it ends with this file updated — a run whose findings are not written
down here costs the next iteration the same hour.

Each iteration:

1. **Pick the next item** from the priority order below. Skip anything whose blocker is a
   decision rather than a fix.
2. **Reproduce narrowly**: `./run-all-tests.sh functional-python-tests <test>`, one test or one
   small batch, sequential, in the background. Never the full suite — that is a 2h answer to a
   5-minute question.
3. **Diagnose to a cause**, in the categories' sense: the thing that actually blocks the test,
   not the assertion that happened to fire first.
4. **Fix, or file.** Mechanical fixture regeneration and framework bugs get fixed. Anything that
   changes what the node accepts, what it reports, or when it says *cannot tell* gets written up
   and left failing.
5. **Re-run the fixed test**, plus any test the fix could plausibly reach.
6. **Update this file**: move the entry to its real category, log the fix in "Fixes landed",
   correct the counts.

Priority order, cheapest-first among things that are actually fixable:

| | Item | Why here |
|---|---|---|
| 1 | the 14 untriaged | Unknown causes are the only thing that can still change the plan. Several are probably already fixed by G. |
| 2 | **O** + **H** — fixtures | Mechanical. Regenerate from a CTAM-mined regtest chain. H needs a snapshot dumped, so it is the longer of the two. |
| 3 | the 3 time-boxed | Cause unread. `feature_loadblock` is already known (a SHA256d block id in `contrib/linearize`); the other two are unread. |
| 4 | **I** — fork at genesis | Fixable, but the fix is consensus-adjacent (see below). Needs a decision first. |
| 5 | **N** — reject reason/stage | Five separate judgement calls, one per test. Needs decisions. |

**Off-limits to the loop.** These are not fixed without the decision being taken explicitly and
recorded in STATUS.md, because each one silently settles a consensus or policy question by
whichever way the test is edited:

- **I** — labelling CTAM's zero state, or falling back to reset-and-replay at height 0. Changes
  when verification says *cannot tell* versus derives a digest.
- **N/`p2p_mutated_blocks`** — whether an unsolicited block naming an unknown parent should get
  its sender disconnected. Inverting the assertion decides it.
- **N/`mining_mainnet`, `mining_basic`, `feature_cltv`, `feature_dersig`** — whether the header
  pass reporting first lost a check the test existed to protect.

Editing a test to expect what the node currently does is a fix only when the node is right.
When that is the open question, the failing test is the record of it and is left failing.

---

## Runs

| # | Date | Scope | Jobs | Result |
|---|---|---|---|---|
| 1 | 2026-08-04 | full suite, baseline | 6 | stopped at 31/280 (~18 min). Killed rather than spend 2.5h on a baseline that categories A–C would invalidate anyway. |
| 2 | 2026-08-04 | targeted re-runs of run-1 failures | 1–6 | see the category tables below |
| 3 | 2026-08-04 | full suite, post-fix | 6 | reached 263/280 in ~21 min, then the machine ran out of memory and the run was killed. **207 results banked: 189 passed, 18 skipped.** Cause of death: `--jobs 6` (see Scheduling). |
| 4 | 2026-08-04 | the 68 tests run 3 never reported | 1 | abandoned at 14/73 — no per-test timeout yet, and `feature_block` was next in the queue |
| 5 | 2026-08-04 | same 68, sequential + time-boxed | 1 | **16 passed, 1 skipped, 56 failed** in 4692s (78 min) |
| 6 | 2026-08-04 | the 14 untriaged, for triage | 1 | **2 passed, 12 failed** in 942s. Causes read; see "The 14 untriaged, triaged" below |
| 7 | 2026-08-04 | fixes 15–16 | 1 | `interface_rpc` 3s, `rpc_createmultisig` 46s — **both pass** |
| 8 | 2026-08-04 | category P, fix 12 | 1 | all 3 past the threading bug; 2 onto category D, `p2p_sendheaders` onto category B |
| 9 | 2026-08-04 | fixes 13–14 | 1 | `p2p_compactblocks` 16s, `p2p_invalid_messages` 9s — **both pass** |
| 10 | 2026-08-04 | does fix 12 reach the sync-timeout cluster? | 1 | **No.** All 7 still fail. Hypothesis refuted; see category I |
| 11–12 | 2026-08-04 | `tool_utils` fixture regeneration | 1 | 17 fixtures regenerated; down to one case, `txcreatesignv1` |
| 13–23 | 2026-08-04 | targeted, not tabulated | 1 | cited inline where they matter (e.g. the category-I blast-radius measurement is run 23) |
| **24** | **2026-08-05** | **full suite, first run against CTAM 0.7.0** | **1** | **218 passed, 44 failed, 7165s (2h)**. See below |
| 25 | 2026-08-05 | the three run-24 failures not in an open category | 1 | `p2p_sendheaders`, `p2p_node_network_limited` ×2, `p2p_leak_tx` ×2 — **all pass** in isolation |
| **26** | **2026-08-06** | **full suite, after the per-block commit cadence** | **1** | **227 passed, 19 skipped, 37 failed** of 283, 6963s. See below |

### Run 26 — the per-block fast-forward cadence

**227 passed, 19 skipped, 37 failed**, sequential, 6963s. Against run 24: **7 fewer failures, 9
more passes**, over a suite two tests larger.

The change under test is
[`architecture/16-trunk-hash-and-overlays.md`](../architecture/16-trunk-hash-and-overlays.md) §6 —
`ReplayAndCommitRun` and `CtamChainRebuild` now commit one block per CTA-SHA256 computation
instead of folding up to sixteen into one, so a replayed chain reports the `trunk_hash` a mined
chain reported.

**No CTAM or reindex test fails.** `ctam_chained_trunk_hash`, `ctam_mining_flows`,
`ctam_node_isolation`, `ctam_reindex_state_identity`, `ctam_restart_coordination`,
`interface_ctam_rest_mining`, `feature_dual_pow`, `feature_reindex_init`,
`feature_reindex_readonly`, `wallet_reindex` and `feature_presegwit_node_upgrade` all pass. Four
of those asserted the *old* cadence and were rewritten to assert the new one — see §3.1 of
[`trunk-hash-test-reaudit.md`](trunk-hash-test-reaudit.md).

**Twelve of the 37 are proven pre-existing**, each by the same A/B: stash the `src/` change,
rebuild, re-run, restore. Identical failure both ways.

| Proven pre-existing by A/B | Reads as |
|---|---|
| `feature_assumeutxo`, `feature_coinstatsindex` | **H** — assumeutxo fixtures |
| `feature_reindex` | the 1500-block fixture time-box ([`../architecture/15-chain-rebuild.md`](../architecture/15-chain-rebuild.md) §7) |
| `rpc_blockchain` ×2, `rpc_generate`, `rpc_getchaintips`, `rpc_getblockfrompeer`, `rpc_invalidateblock`, `p2p_unrequested_blocks` | **O-10** neighbourhood — see the caveat below |
| `validation_chainstate_tests`, `validation_chainstatemanager_tests` (C++) | same assumeutxo snapshot-hash mismatch as **H** |

**The remaining 25 are not proven by this run.** They map onto open categories by inspection —
`feature_block` → **C-04**, `wallet_basic` → **S**/**O-09** (it fails with exactly that item's
height-217 `Block index corruption` message), the
`feature_init`/`feature_blocksdir`/`feature_config_args`/`feature_framework_startup_failures`
cluster → the no-CTAM-server startup group, `wallet_assumeutxo`/`rpc_dumptxoutset` → **H**,
`tool_utils` → **R**, `feature_signet`/`tool_signet_miner`/`mining_mainnet` → **Q**/time-box — but
inspection is not an A/B and this file's own rule says so. The seven that would most repay a real
baseline are the block-import, IBD, reorg and mining ones: `p2p_invalid_block` ×2,
`p2p_ibd_stalling` ×2, `p2p_mutated_blocks`, `p2p_headers_sync_with_minchainwork`,
`mining_basic`, `feature_loadblock`, `feature_remove_pruned_files_on_startup`. Those are the paths
a commit-cadence change could plausibly reach.

**One discrepancy worth not smoothing over.** `rpc_preciousblock` fails here and **passed** in an
isolated run on the same binaries earlier the same day. Treated as contention or a flake, not as a
result, until someone re-runs it.

**`rpc_invalidateblock` is not obviously O-10.** It fails at `submitheader` with `bad-height`,
where O-10's signature is `ctam-state-mismatch: CTAM has no retained verification lineage`.
Pre-existing either way (A/B), but it may be a second failure mode in the same area rather than an
instance of that item.

### Run 24 — the CTAM 0.7.0 / `trunk_hash` adoption

**218 passed, 44 failed** of 281, sequential, 7165s. The comparison that matters is against the
*categories* below rather than against a previous total, because run 24 is the first full
sequential run since several fixes landed.

**Every one of the 44 falls in an open category already recorded here.** Counted by cause: 13 in
**I** (fork/rewind at genesis), 5 in **N**, 4 in **O**, 4 in the no-CTAM-server startup cluster,
4 in **C′** (cost), 3 time-boxed at 600s, 2 in **H**, 1 each in **Q**, **R**, **S**, plus the
category-G stragglers (`rpc_getblockstats`, `rpc_scanblocks`,
`feature_remove_pruned_files_on_startup`).

**No regression from the `trunk_hash` adoption.** Three run-24 failures were *not* in an open
category — `p2p_sendheaders` (P, fixed), `p2p_node_network_limited --v1transport` (J, fixed), and
`p2p_leak_tx` (which turned out not to have failed at all; it only left a datadir). All three pass
in isolation (run 25), and all three passed in an earlier partial run on **identical binaries**.
Recorded as flakes, with the evidence, rather than as "probably fine":

- `p2p_sendheaders` fails with `HTTP 404` on `GET /branches/{key}` immediately after `solve()` —
  the CTAM server saying the branch is gone. That is server-side, and no client-side cache key can
  cause it.
- `p2p_node_network_limited` fails as a `sync_all()` timeout, and only on `--v1transport`;
  `--v2transport` passed in the same run.
- The only solver change in this cycle is which value keys the trunk-invalidation tuple
  (`trunk_key` → `trunk_hash`). `trunk_hash` moves **strictly more often** — it also moves on
  uncheckpointed commits, where height and hash do not — so invalidation became *more* eager, not
  less.

**What run 24 does not show, and should not be read as showing.** A green-for-its-category result
is not evidence that the tests in category **G** are asserting the right thing; they pass because
the rebuild produces ids the node accepts, which is a weaker claim than the rebuild producing the
same *state*. That distinction, and what to do about it, is
[`trunk-hash-test-reaudit.md`](trunk-hash-test-reaudit.md) §3.1.

**Suite total after runs 3+5: 205 passed, 19 skipped, 56 failed, of 280.**

Timing, run 5 (sequential, release CTAM daemon). Three tests hit the 600s time-box and were
killed: `tool_signet_miner`, `feature_loadblock`, `feature_block`. Next slowest were
`p2p_ibd_stalling` (458s/457s), `feature_assumevalid` (415s) and `p2p_blockfilters` (318s) — all
failures, so those numbers are how long they took to give up, not honest cost. The slowest healthy
test in the batch was `feature_csv_activation` at 113s.

For comparison, run 1 before any fix: 31 tests in ~18 minutes at 6 jobs, projecting ~2.7h for the
full suite, most of it CTAM in a debug build (category C).

---

## Fixes landed

| # | Fix | Where | Category |
|---|---|---|---|
| 1 | `CBlockHeader.hash_hex`/`hash_int` return the CTAM digest, not SHA256d | `test_framework/messages.py`, `test_framework/ctam_block_solver.py` | A |
| 2 | Identify a header from the node's own index when it is on a node's active chain, before asking CTAM | `ctam_block_solver.py` (`_id_from_node_index`) | A |
| 3 | `_select_base()` reports why each node declined instead of a bare "nobody knows the parent" | `ctam_block_solver.py` | diagnostics |
| 4 | Regtest CTAM rewind runway 16 → 288 | `test/ctam/ctam_server_bootstrap.py` | B |
| 5 | Prefer a `target/release` CTAM daemon; `CTAM_PROFILE=debug` to pin the old one | `test/ctam/ctam_server_bootstrap.py` | C |
| 6 | Stop per-node CTAM daemons even when a test fails | `test_framework/test_framework.py` | E |
| 7 | `feature_block.py`'s three hand-built `CBlock()`s set `nHeight` | `test/functional/feature_block.py` | D |
| 8 | Log the reject reason in `MaybePunishNodeForBlock()` | `src/net_processing.cpp` | F |
| 9 | `--jobs` defaults to 1; `PARALLEL_SAFE_SCRIPTS` opt-in list | `test/functional/test_runner.py` | M |
| 10 | `--test-timeout` (600s), killing the test and reaping its leftover processes | `test/functional/test_runner.py` | M |
| 11 | `preimage_id_hex`/`preimage_id_int`, and two tests that chain or solve unanchored headers | `messages.py`, `p2p_header_height_claims.py`, `p2p_mutated_blocks.py` | L |
| 12 | Per-thread RPC connections for the solver, so an id derived from a p2p callback does not kill the p2p connection | `ctam_block_solver.py` (`_rpc`) | P |
| 13 | `test_compactblocks_not_at_tip` sets `nHeight` after repointing `hashPrevBlock` | `p2p_compactblocks.py` | D |
| 14 | `test_invalid_pow_headers_msg`'s hand-built `CBlockHeader()` sets `nHeight` | `p2p_invalid_messages.py` | D |
| 15 | Genesis id read from the node instead of a baked-in constant | `interface_rpc.py` | O |
| 16 | Regtest bech32 HRP is `bngr`, via `REGTEST_BECH32_HRP` | `rpc_createmultisig.py` | O |
| 17 | Versionbits warning period/threshold are 4/3 on BNG regtest, not Core's 144/108 | `feature_versionbits_warning.py` | Q |
| 18 | `solve()` retries a stale-snapshot 409 on the mining job instead of raising | `ctam_block_solver.py` | T |
| 19 | 17 `bitcoin-tx` fixtures, plus the addresses and WIF keys in the test arguments, re-encoded for BNG's chainparams | `test/functional/data/util/*` | R |
| 20 | `_materialize_parent()` skips the rewind when the fork point already *is* the trunk tip | `ctam_block_solver.py` | T |
| 21 | `base_hash` and snapshot sha256 regenerated (verified reproducible first) | `rpc_dumptxoutset.py` | O |
| 22 | Genesis id in the expected rescan log line read from the node | `wallet_importdescriptors.py` | O |
| 23 | `assert_hexblock_hashes` compares the served 119-byte header instead of SHA256d of 80 bytes | `rpc_blockchain.py` | O |
| 24 | Fast-forward chain dump regenerated (115-byte headers → 119); the test re-dumps it whenever the file is absent | `data/fastforward_blockchain/blocks.json` | O |
| 25 | `rpc_getblockstats` fixture chain rebuilt: wallet enabled only for `--gen-test-data`, mocktime derived from genesis instead of a 2018 constant, `settxfee` deprecation opt-in, genesis id read from the node, two UTXO byte totals refreshed | `rpc_getblockstats.py`, `data/rpc_getblockstats.json` | O |

---

## Failure categories

Categories are assigned by root cause, not by symptom. A test appears once, under the cause that
actually blocks it; if fixing that cause reveals a second, the entry moves.

### A — `CBlockHeader.hash_hex` / `hash_int` computed SHA256d — **fixed**

`messages.py` derived a block's id as `hash256(self._serialize_header())`. Under GIP-0003 the
block id **is** the CTA-SHA256 digest (`spec/03-block-identity.md` §1), so every Python-side id
disagreed with every id the node reported. Two shapes:

- direct comparison — `assert_equal(node.getbestblockhash() == block.hash_hex, accepted)`
  (`p2p_segwit.py:146`) → `not(False == True)`;
- keyed lookup — `p2p.py` books received blocks into `block_receive_map[block.hash_int]`, which
  a test then indexes with an id it got over RPC (`feature_maxuploadtarget.py:117`) →
  `not(0 == 1)`, i.e. the key is simply absent.

It also broke the solver's own bookkeeping: `ctam_block_solver.py` keyed `_branches` and
`_solved` on `block.hash_hex` but looked them up by `f"{block.hashPrevBlock:064x}"`, a real block
id. Those were different strings, so the retained-branch cache and the locally-mined-parent
replay path never hit and every solve re-materialized its parent from scratch.

**Fix.** The id now comes from the daemon, via `CtamBlockSolver.block_id()`, memoized on the
header bytes (tests read `.hash_hex` inside `wait_until` predicates, and an unmemoized property
turns each poll into a round trip). Three sources, cheapest first:

1. `solve()` already receives `digest_hex` in the mining-job response — recorded there, so a
   freshly solved block costs nothing extra;
2. **the node's own index** — a BNG header carries its height, so a header on some node's active
   chain is identified by `getblockhash(header.nHeight)` plus a serialized-header comparison.
   Exact, two RPCs, no CTAM. This is the common case: tests ask about blocks they received from a
   node, and `wait_for_block()` re-reading a stale `last_message` asks about ones from much
   earlier in the chain;
3. otherwise `POST crypto/cta_sha256` with `keep_branch: False` against the base `_select_base()`
   picks — verify-and-forget, so asking for an id never moves the trunk or disturbs a retained
   branch.

Byte order: `uint256{digest}` in `src/node/ctam_miner.cpp:453` treats `digest_hex` as the internal
little-endian representation and `ToString()` reverses it, so the id is the digest read backwards
— the same convention `_digest_value()` already used, settled in CTAM 0.5.1.

`CBlockHeader.preimage_id_hex` was added for the old value: SHA256d of the header bytes, the
local preimage id (`GetHeaderPreimageId()` in C++). It identifies the bytes and says nothing about
the proof of work.

Confirmed fixed: `p2p_segwit.py`, `feature_maxuploadtarget.py`, `feature_bip68_sequence.py`.

### B — CTAM's regtest rewind runway was too shallow — **fixed**

With ids coming from the daemon, deriving one for a header whose parent is not the trunk tip means
rewinding to that parent first, and the daemon refuses past its retained runway:

```
404 rewind-history-unavailable:
  rewind history for 54 steps is not available (only 16 retained)
```

`REGTEST_REWIND_HISTORY_DEPTH` was 16, on the reasoning that a longer runway "buys a runway no
functional test uses". That stopped being true when ids became digests. Raised to 288, CTAM's own
default.

288 alone was not enough — `p2p_node_network_limited.py` asked for 291 steps on a ~292-block
chain. Fix 2 (identify from the node's index) is what actually removes the deep-rewind traffic;
the raised runway covers what is left.

### C — a debug-build CTAM daemon is too slow for the RPC timeout — **fixed**

`generate(98)` in one call, and `generatetodescriptor` of a few hundred blocks, overran the 30s
RPC timeout:

```
'generatetoaddress' RPC took longer than 30.000000 seconds
```

The bootstrap only ever looked in `target/debug`. The playbook already noted the daemon logging
~68 mining attempts/second there. `ctam_binary_path()` now prefers `target/release` and falls back
to `target/debug`; `CTAM_PROFILE=debug` pins the old behaviour for debugging the daemon itself.

Effect on `p2p_segwit.py`: failed at 116s on a debug daemon, passes in 82–85s on a release one,
having done considerably more work in the meantime. The C++ suite's 966s should move too.

Confirmed fixed: `mempool_updatefromblock.py`, `feature_taproot.py`, `p2p_segwit.py`.

### D — hand-built `CBlock()` leaves BNG's header fields at their defaults — **fixed for `feature_block`**

`CBlock()` zeroes `nHeight`. Consensus requires a header's own height to equal its parent's plus
one, so a block assembled field-by-field is rejected as a bad header before it ever reaches the
thing the test was written to check. `create_block()` in `blocktools.py` sets it; the three
by-hand blocks in `feature_block.py` (b44, b45, b46) did not.

This is the playbook's pattern 3 in its Python form. Other by-hand `CBlock()`s to check when their
tests are reached: `interface_ipc.py:77`, `mining_mainnet.py:58`, `mining_basic.py:221` and `:427`,
`interface_zmq.py:221`.

### E — a failing test leaks its CTAM daemons into the next run — **fixed**

`shutdown()` skipped `_stop_ctam_servers()` on failure, alongside the deliberate upstream choice
to leave `bitcoind` running for inspection. But a CTAM port is derived from the test's index, so
the next run of that same test finds the port taken and **skips**:

```
p2p_segwit.py | ○ Skipped | 0 s
  (CTAM daemon unavailable for node 0: port 26000 on 127.0.0.1 is already in use,
   most likely by a leftover CTAM daemon from an earlier run)
```

A skip reads as `ALL ✓ Passed`, which is how this hides. The daemons are now stopped either way;
their state directories live under the retained tmpdir and are not removed, so nothing that failed
becomes harder to look at.

### F — reject reasons were invisible for block messages — **fixed**

`feature_block.py` asserts on reject reasons (`high-hash`, `bad-cb-missing`, …). Checks that used
to run inside `ProcessNewBlock` now run in the `ProcessNewBlockHeaders` call that the block-message
handler makes first — because the id a block message lacks is exactly what they produce. Nothing
logged `header_state`, so every one of them read as a bare `invalid block header received` and
`assert_debug_log(['high-hash'])` failed on a node that was rejecting the block correctly and for
the right reason. `src/net_processing.cpp` now logs the state.

### The 56 failures, by cause

Grouped from run 5's tracebacks. Counts are tests, and the `--v1transport`/`--v2transport`
variants of one script count separately because that is how the runner reports them.

| Cause | n | Tests |
|---|---|---|
| **G** — `-reindex` did not rebuild the chain — **fixed** | was 14, was really 4 | Fixed: `feature_reindex_init`, `feature_reindex_readonly`, `wallet_reindex`, `feature_presegwit_node_upgrade`. The other 10 were mis-attributed to this cause; see the section below for what each actually fails on. |
| **I** — competing chains / a fork CTAM cannot rewind to (4 of these re-tested in run 10 and still fail: not the fix-12 threading bug) | 13 | `feature_abortnode`, `rpc_preciousblock`, `p2p_unrequested_blocks`, `rpc_getchaintips`, `rpc_generate`, `rpc_txoutproof`, `p2p_ibd_stalling` ×2, `p2p_invalid_block` ×2, `p2p_v2_transport`, `rpc_getblockfilter`, `rpc_invalidateblock`, `wallet_orphanedreward` |
| **N** — reject reason or reject *stage* changed | 5 | `feature_cltv`, `feature_dersig`, `mining_basic`, `mining_mainnet`, `p2p_mutated_blocks` |
| **O** — hard-coded hash or size fixtures | 5 | `rpc_blockchain` ×2, `rpc_dumptxoutset`, `rpc_getblockfrompeer`, `ctam_mining_flows` |
| **H** — assumeutxo fixtures | 2 | `feature_assumeutxo`, `wallet_assumeutxo` |
| time-boxed at 600s, cause not yet read | 3 | `feature_block`, `feature_loadblock`, `tool_signet_miner` |
| ~~not yet triaged~~ — **triaged in run 6** | was 14 | 2 now pass; the other 12 are redistributed below |

Run 6 emptied the untriaged bucket. Its 14 became: 2 passing, 2 fixed under **O**, 3 under new
category **P**, 2 under new category **Q**, 2 cost failures (**C′**), 1 joining the
no-CTAM-server startup cluster, and 2 that need one more level of digging (`wallet_basic`,
`tool_utils`). See "The 14 untriaged, triaged" below.

Two clusters account for **27 of 56**, and both are node behaviour rather than test fallout: G
below, and I below. Nothing further in this suite is worth chasing until those two are decided.

### The 14 untriaged, triaged (run 6)

Run 5 predated the category-G chain-rebuild fix, so the batch was re-run before being read.
**Two now pass unaided**: `p2p_blockfilters` (406s) and `feature_csv_activation` (91s). The other
twelve, by cause:

| Test | Cause | Category |
|---|---|---|
| `interface_rpc` | batch-request fixture baked in the old genesis id (`d5d89b21…`; node says `a319cd55…`) | **O** — fixed |
| `rpc_createmultisig` | `assert madd[0:4] == "bcrt"` — regtest's HRP is `bngr` | **O** — fixed |
| `p2p_compactblocks` | `on_cmpctblock` reads `header.hash_int` off an announced compact-block header | **P** (new) |
| `p2p_sendheaders` | `on_headers` reads `x.hash_int` off each announced header | **P** (new) |
| `p2p_invalid_messages` | mines a header with `solve_ctam_block()`, node does not take it as a headers-only tip | **P** (new) |
| `p2p_headers_sync_with_minchainwork` | expects `Ignoring low-work chain (height=14)`; never logged | **Q** (new) |
| `feature_versionbits_warning` | a versionbits warning fires when the test asserts there is none | **Q** (new) |
| `feature_signet` | `generatetoaddress` overruns the 30s RPC timeout on signet | **C′** — cost |
| `feature_assumevalid` | mines a 2100-block fixture through CTAM; 316s and still going | **C′** — cost |
| `feature_framework_startup_failures` | asserts on a specific bitcoind startup error, gets the CTAM trunk-alignment one | joins the `feature_blocksdir`/`config_args`/`init` cluster |
| `wallet_basic` | `restart_node(0, ["-spendzeroconfchange=1"])` fails | untriaged, one level deeper |
| `tool_utils` | `bitcoin-util` output mismatch (`data_mismatch`/`formatting_mismatch`) | untriaged, one level deeper |

Two new causes fall out of this, and both are worth their own section because they are node- or
framework-level rather than per-test:

### P — deriving a block id from a p2p callback broke the p2p connection — **fixed**

`p2p_compactblocks` and `p2p_sendheaders` both book announced headers into a set keyed by
`hash_int`, inside the `on_cmpctblock`/`on_headers` callback — the standard upstream shape. Under
fix 1 that id costs RPCs, and those callbacks run on the **network thread**. `TestNode` holds
exactly one `http.client.HTTPConnection` and that class is not thread-safe, so the lookup reused
the connection the main thread was mid-request on:

```
http.client.CannotSendRequest: Request-sent
→ Connection lost to 127.0.0.1:11108
→ assert self.is_connected
```

The visible failure was therefore the *p2p connection dying*, not an id lookup failing, and the
test then fell over somewhere unrelated. Both died in 3–7 seconds, at the first announcement.

**Fix (12).** `CtamBlockSolver._rpc(node)` returns the node's own handle on the main thread and a
per-thread connection everywhere else, made once and kept for the thread's life. Applied to every
RPC the solver makes — `_id_from_node_index`, `_drain_tip_commits`, `_select_base_once` — and the
thread-local is dropped on `configure()`, since a restarted node listens on the same URL behind a
new process. `use_cli` nodes shell out per call and are passed through unchanged.

This bug was latent in any test that reads `.hash_hex`/`.hash_int` from a p2p callback, so it is
worth suspecting anywhere else in this suite that a p2p test fails at its first announcement.

With it fixed, all three moved past it and onto real causes:

- **`p2p_compactblocks`** — category D. `test_compactblocks_not_at_tip` builds a block from the
  tip's `getblocktemplate`, then repoints `hashPrevBlock` five blocks back without touching
  `nHeight`, so the header claims a height five too high and is rejected before it can be recorded
  as the headers-only tip the test looks for. **Fix (13)**: set `nHeight = cur_height - 4`.
- **`p2p_invalid_messages`** — category D as well, and the reason is worth stating plainly: a bare
  `CBlockHeader()` leaves `nHeight` at 0 while its parent is genesis, so the node rejected the
  *valid* header the test sends first and disconnected the peer for it — many asserts before the
  invalid-PoW case the test is named for. **Fix (14)**: `nHeight = blockheader_tip.nHeight + 1`.
  This is the pattern-3 list in category D growing a `CBlockHeader()` entry alongside its
  `CBlock()` ones.
- **`p2p_sendheaders`** — now runs 55s instead of 7s and fails deeper, in `test_nonnull_locators`,
  on the solver rather than on threading: `no node with a CTAM backend knows parent 7ddf68e0…`,
  the daemon answering 422 to a `branches/5/rewind`. That is category B's shape, not P's, and it
  is the one of the three still open.

### U — the three time-boxed tests, read

Run 16 gave both unread ones a full 600s each. Neither is a timeout in the ordinary sense.

**`feature_block` — a node bug, STATUS C-04.** It gets a long way in (every "Reject a block with…"
case passes) and stalls at *"Accept a previously rejected future block at a later time"*. The node
answers `invalid header received (duplicate-invalid)`, so the test waits for a tip that can never
arrive until the time-box kills it.

Cause: `ProcessBlockHeader()` caches the preimage id of every header `ContextualCheckBlockHeader()`
rejects, and `time-too-new` is among them — the one rejection reason the passage of time cures. The
test advances mocktime two hours precisely to prove the block becomes acceptable; the node has
blacklisted the bytes. Filed as **C-04**; a liveness hazard beyond this test, since ordinary clock
skew makes a peer's slightly-early block permanently unacceptable.

Note this also means the earlier "cause not yet read" was hiding a node bug behind a duration.

**`tool_signet_miner` — cost, like `feature_signet`.** Stalls immediately after *"Signet node with
single signature challenge"*, i.e. in signet mining itself. Same family as the two **C′** entries;
no evidence of a correctness problem, and it wants the mining cost addressed rather than a fix.

**`feature_loadblock`** is unchanged and still the known `contrib/linearize` SHA256d block id.

### S — a reindexed node can refuse to restart on its own chain — **open, node bug, STATUS O-09**

**Blocks `wallet_basic.py`.** This is the one finding in this run that is not test fallout.

`wallet_basic` reindexes node0 at line 470, the rebuild succeeds (218 ids, 55 commits, trunk at
218), and the restart at line 656 aborts:

```
Error: Block index corruption: block 0813a649…dcfc at height 217:
CTA-SHA256 digest does not meet the expected work requirement. Restart with -reindex to recover.
```

No `-reindex` on the failing start; the chain is the node's own. The two restarts in between both
logged `RecheckRecentBlockProofs()` cannot-tells — `409 rewind-history-mismatch` at heights 214 and
216 — so the trunk's retained history stopped matching the rewinds the startup recheck asks for as
soon as the rebuild ran. On the third restart the rewind returned a *confident wrong answer*
instead: a digest that misses the target, reported as corruption.

Because the pure header check runs first and passed, `header.nBits == expected.nBits` — so it is
the digest that is wrong, i.e. the replay ran against the wrong parent state. Filed as **O-09**;
the fix is consensus-adjacent (it changes when verification says cannot-tell versus derives a
digest), so it is not being made from the test side.

Worth re-reading the category I entries against this: several of them restart nodes.

### R — `tool_utils`: address-encoding fixtures, and one signature — **17 fixed, 1 open**

Nothing here is about block ids. `test/functional/data/util` carries Core's mainnet address
encodings, and BNG's chainparams give mainnet different ones — base58 `PUBKEY_ADDRESS` 38 (`G…`)
against Core's 0 (`1…`), `SCRIPT_ADDRESS` 23, `SECRET_KEY` 166 against 128, and `bech32_hrp`
`bng` against `bc`. So `bitcoin-tx -json` prints `GWxMgo…` where the fixture says `1E7SGg…`.

Three layers, all mechanical:

1. **Expected outputs** — 17 `*-out.json`/`*.json` fixtures regenerated. Not wholesale: each
   candidate was diffed field-by-field against the tool's output first and rewritten **only** when
   the sole differing keys were `address` and `desc` inside a `scriptPubKey`. A wholesale
   regeneration would have absorbed any other drift silently, which is how a fixture refresh turns
   into a hidden behaviour change.
2. **Test arguments** — `bitcoin-util-test.json` passed Core mainnet addresses *into* the tool
   (`outaddr=0.18:13tuJJ…`), which BNG rejects with `invalid TX output address`, so five cases
   could not run at all. Re-encoded the same hash160 under BNG's prefixes (21 occurrences, 3
   distinct addresses), which leaves every resulting scriptPubKey byte-identical.
3. **WIF private keys** — same problem, `privatekey not valid`. Two distinct keys, 9 occurrences,
   re-encoded from version 128 to 166. The payload is untouched, so the keys are the same keys.

**Still open: `txcreatesignv1`.** With the WIF fixed the case runs, and the signature it produces
differs from the fixture's:

```
old (Core fixture): 30440220131432090a6af42da3e8335ff110831b41a44f4e9d18d88f5d5027838…
new (BNG tool)    : 304402203c1e996a34b06abc716f7a4d47d9ba1f8f5ea70e59bc9933b0fb00d73…
```

Same key (WIF for privkey 1), same pubkey, same DER length, both low-R, and the tool is
deterministic across runs — so this is not flakiness. The guard refused to regenerate it and that
refusal stands: **a changed signature is not an address-encoding difference**, and absorbing it
into the fixture would record whatever the signing path now does without anyone having decided it
should do that.

What is *not* yet established: whether the two sign the same message. Reconstructing the legacy
sighash in Python (`LegacySignatureHash` + `ECPubKey.verify_ecdsa`) verifies a locally generated
signature but verifies **neither** the old nor the new one, so the Python reconstruction disagrees
with the C++ signing path and cannot arbitrate between them. That disagreement is itself worth
knowing about. Resolving this means reading the C++ signing path, and it is a *transaction* sighash
question, orthogonal to GIP-0003 — so it is filed here rather than guessed at.

### Q — 1 of 2 read: a test covering a deliberately deleted feature

**`p2p_headers_sync_with_minchainwork` — not a bug, a coverage gap.** The test expects node2 to
log `Ignoring low-work chain (height=14)`. It never does, because **the node cannot**:
`src/headerssync.*` no longer exists and the string appears nowhere in `src/`. Headers presync was
deleted with the block-id change (`spec/03-block-identity.md`), and low-work chain rejection went
with it.

The node's own logs make it unambiguous — node2 accepted all fourteen headers, one per message,
`Synchronizing blockheaders, height: 1` through `height: 14`, and rejected nothing. Upstream this
is the anti-DoS path that refuses to store a low-work chain at all.

So this test now covers a feature the tree does not have. It fails honestly and should keep
failing: editing it to expect acceptance would delete the record that minchainwork enforcement is
missing. It belongs with the presync items in STATUS — **P-02**, **P-03**, **P-04** — and should
be retired or reinstated with them, not fixed here.

**`feature_versionbits_warning` — fixed.** The test hard-codes Core's regtest versionbits numbers,
`VB_PERIOD = 144` and `VB_THRESHOLD = 108`. They do not describe this chain. The unknown-bit
warning does not use a deployment's period: on a test chain `WarningBitsConditionChecker`
(`src/versionbits.cpp`) takes `DifficultyAdjustmentInterval()` and three quarters of it. BNG's
regtest retargets every **four** blocks — `nPowTargetTimespan = 4 * 10 * 60` over a 600s spacing —
so the window is 4 and the threshold 3.

With Core's numbers the "below threshold" phase sends 107 consecutive signalling blocks, which
fills whole 4-block windows at 100% and raises exactly the warning the test then asserts cannot be
there yet. The node was right and the test was measuring the wrong chain. **Fix (17)**: the two
constants, with the derivation written down so they cannot quietly go stale again.

That exposed a second, unrelated fault underneath — see fix 18.

### T — the solver did not retry a stale-snapshot 409 on the mining job — **fixed**

With fix 17 in place `feature_versionbits_warning` failed one line earlier, at the first
`block.solve()`, on a bare `HTTPError: HTTP Error 409: Conflict`.

The module's own header already names this case: a 409 means "the trunk moved between the
`GET /status` snapshot a branch was built from and the request that used it… ordinary
concurrency". `_select_base()` retries it `BASE_ATTEMPTS` times. But `solve()` then posts the
mining job carrying `expect_height`/`expect_block_hash` **from that same snapshot**, and a 409
there was not retried — it propagated out of the framework as a raw urllib error.

It surfaced now only because the test got shorter: with `VB_PERIOD = 144` the node mined 144 blocks
before Python solved anything and the trunk had long settled; at 4 blocks the node is still
committing when the solver posts.

**Fix (18).** `solve()` re-reads the status and re-selects the base on a 409, bounded by the same
`BASE_ATTEMPTS`, forgetting that URL's branches between attempts. A 409 that survives every attempt
now raises with the daemon's own error body instead of a bare stack trace. Non-409 statuses still
propagate untouched.

This is a framework fix, so it is worth suspecting anywhere a test solves shortly after the node
mines.

**A second one, same family — `p2p_sendheaders` (fix 20).** It failed with

```
no node with a CTAM backend knows parent 6f472921…
  (node0: 422 for /branches/5/rewind: "back_to_height must be less than tip_height")
```

The message was not merely wrong, it was backwards: every node knew that parent. What the solver
had actually done was ask for a **zero-step rewind**. `_materialize_parent()` creates a fresh
branch — which already sits at the trunk tip — and then rewinds it to the fork point. When the fork
point *is* the tip there is nothing to undo, and CTAM rejects a zero-step rewind outright. The 422
landed in `UNAVAILABLE_PARENT_STATUSES`, so it was reported as an unknown parent.

Now the rewind is issued only when the common ancestor is strictly below the trunk tip; otherwise
the replay simply extends the branch. `p2p_sendheaders` passes in 82s.

Both of these were the shared solver, not the tests that surfaced them — as were fixes 12 and 18.
Four of the six tests fixed in this session were held up by framework faults, each wearing the
costume of an unrelated per-test failure.

### L — an unanchored header has no block id — **fixed (regression from fix 1)**

Introduced by making `hash_hex`/`hash_int` go to CTAM. Two tests deliberately build headers on a
parent nobody has — `p2p_header_height_claims.py` chains eight headers off `0xdeadbeef…`, and
`p2p_mutated_blocks.py` sets `hashPrevBlock = 123` — and then asked for an id. There is no CTAM
state to replay against, so there is no CTA id, and the framework raised.

Raising is right; silently returning a SHA256d value would reintroduce exactly the bug fix 1
removed. What was missing was a name for the thing that *does* exist:
`CBlockHeader.preimage_id_hex`/`preimage_id_int` (`GetHeaderPreimageId()` in C++). Those tests now
chain by preimage id, and `p2p_mutated_blocks` no longer calls `solve()` on its unconnected block —
no work can be produced for a header with no parent state, and the node rejects it as
`prev-blk-not-found` while resolving the parent, before any work is checked.

`p2p_header_height_claims.py` passes. `p2p_mutated_blocks.py` now fails on category N instead.

### G — `-reindex` did not rebuild the chain — **fixed**

The cause was missing functionality, not a bug: nothing on the CTAM client side knew about the
import. A BNG id is a CTA-SHA256 digest against its parent's CTAM state, so re-reading blocks from
disk means re-deriving every id, and `ReplayAndCommitRun` cannot do that — it takes
`bng_block_hash` as an *input*. `-reindex` therefore accepted genesis, failed to anchor block 1,
hit `if (state.IsError()) break;` and printed "Reindexing finished" over a 218-block file in 5 ms.

Fixed by `CtamChainRebuild` (`src/crypto/ctam_client.{h,cpp}`) driven from
`LoadExternalBlockFile`, plus the rule that a rebuilding import owns the CTAM trunk. Design and
the six ways the built thing differs from the design:
[`architecture/15-chain-rebuild.md`](../architecture/15-chain-rebuild.md). Tracker: **O-06**,
**O-07** (both done), **T-09** (unit coverage, done), **O-08** and **T-10** (what is still open).

Now passing: `feature_reindex_init`, `feature_reindex_readonly`, `wallet_reindex`,
`feature_presegwit_node_upgrade`, `feature_reindex`'s four `reindex()` cases and `out_of_order()`,
and both `-reindex` sub-tests inside `feature_coinstatsindex`. `ctam_restart_coordination.py`
still passes. A reindex spends one trunk commit per block, which is what lets
[`ctam_reindex_state_identity.py`](../../../../test/functional/ctam_reindex_state_identity.py)
assert the rebuilt trunk reports the identity the mined chain reported
([`architecture/16-trunk-hash-and-overlays.md`](../architecture/16-trunk-hash-and-overlays.md)).

The earlier hypothesis in this section — that Core's out-of-order handling was the issue — was
wrong. The opposite turned out to be true: that machinery is what makes the rebuild possible,
because the acceptance order it produces is already parent-before-child, which is exactly the
linear run one overlay branch needs. `out_of_order()` passes without a pre-pass being written.

**Six tests in the original table of 14 were never this cause** and stay open under their own:

| Test | Actual cause |
|---|---|
| `feature_loadblock` | `contrib/linearize/linearize-data.py` reads an 80-byte header and takes SHA256d of it as the block id. BNG's header is 119 bytes and its id comes from CTAM. The test hangs generating `bootstrap.dat` and never reaches `-loadblock`, which is consequently still functionally uncovered. |
| `feature_blocksdir`, `feature_config_args`, `feature_init` | Start a node with no CTAM server and assert on a specific init error; they get the CTAM-mandatory "Failed to align CTAM trunk state to the active chain" instead. Pre-existing, unrelated to the import. |
| `rpc_getblockstats` | `Target block height 101 after current tip 0` — hard-coded fixture, category O/H. |
| `rpc_scanblocks` | `not(13006 == 320712)` — hard-coded fixture. |

And two more that reach the reindex and then fail past it:

| Test | Actual cause |
|---|---|
| `feature_reindex` | All reindex cases pass; `continue_reindex_after_shutdown()` then mines a 1500-block fixture in one `generate` call and exceeds the framework's 30 s RPC timeout before any reindex starts. |
| `feature_coinstatsindex` | Both reindex sub-tests pass; fails later in "index can handle reorgs" with a 60 s block-sync timeout. |
| `feature_remove_pruned_files_on_startup` | Fails at `assert_equal(len(ls_files()), 4)` — 6 block files after pruning 800 blocks, *before* the reindex case is reached. |
| `wallet_importdescriptors` | Asserts on a `Rescan started from block <hash>…` log line carrying a hard-coded id — a stale fixture, category O/H. Uses no reindex flag; was never this cause. |

### H — assumeutxo fixtures are pre-change SHA256d hashes — **open, known**

**Blocks: `feature_assumeutxo.py`.**

```
assumeutxo block hash in snapshot metadata not recognized (hash: 5176ff6d…).
The following snapshot heights are available: 110, 200, 299.
```

Already recorded in the playbook under "Known-stale fixtures": `kernel/chainparams.cpp` regtest
`m_assumeutxo_data` at heights 200 and 299 are still ids from before the change (110 was
regenerated). Regenerate from CTAM-mined regtest chains. Mechanical, but it needs a chain built
and a snapshot dumped, so it is not a five-minute edit.

### I — a chain that forks at genesis can never be verified — **open, not fixed**

**Blocks: `feature_abortnode.py`.** Suspected in `p2p_node_network_limited.py` (category J).

`feature_abortnode.py` gives node0 three blocks and node1 three *different* blocks, then connects
them and expects node0 to attempt a reorg and abort on the deleted undo data. Node0 never aborts,
because it never accepts node1's headers in the first place:

```
[warning] CTAM proof-of-work validation state mismatch (code=):
          CTAM cannot rewind to the requested header parent
```

**Root cause, traced.** `src/node/ctam_miner.cpp:721` refuses any rewind with `rewind_height <= 0`.
The two chains diverge at genesis, so the common ancestor is height 0 and every one of node1's
headers is a cannot-tell.

**What is actually missing is a name, not a state.** An earlier version of this section said CTAM's
"pre-genesis state is unlabelled" and that "the runway genuinely cannot reach height 0". Both are
wrong, and the wording sent at least one later reader down the wrong path. Corrected against the
code:

*The zero state is not pre-genesis — it **is** genesis.* Genesis is never committed; its digest is
derived from the zero state (`src/init.cpp`, "Block identity starts at the zero-state CTA-SHA256 of
genesis"). So CTAM with zero commits ≡ the BNG chain at height 0, and the first commit is height 1
whose true `prev_height` is 0.

*The undo record already retains everything needed to restore that state.* In
`ctam/src/state/store.rs` `CommittedBranchState`, `prev_context_size`, `prev_ctx_seed`,
`prev_trunk_key` and `branch` are all plain values. Only `prev_height`/`prev_block_hash` are
`Option`, and they are `None` on the first commit because `machine.rs` derives them from
`parent_metadata` — the *previous commit's* metadata — and there is no previous commit:

```rust
prev_height: parent_metadata.as_ref().map(|metadata| metadata.height),
```

So the physical state is there; what is absent is the BNG identity of the state the undo lands on.
That identity is a constant, `(0, genesis id)`.

*Three sites then give up on the missing pair* — the runway walk breaks (`machine.rs:1278`) and two
validators error with "retained branch history has no parent checkpoint to rewind to"
(`machine.rs:1426`, `:1717`). BNG refuses even earlier, at the `rewind_height <= 0` guard.

The Python solver hit the same wall independently: `_materialize_parent()` raises when
`common["height"] == 0`.

**So the fix is plumbing, not a decision about labels.** The first commit should record
`prev_height: Some(0)` and `prev_block_hash: Some(<genesis id>)`. CTAM must not hardcode that —
genesis differs per network — so bitcoind, the only component that knows it, supplies it as the
parent metadata for the first commit. The three `else`/`_ =>` arms then stop firing and the guards
relax from `<= 0` to `< 0`.

Reset-and-replay at height 0 remains a fallback option, but it is the expensive path and a trunk
reset destroys every other branch, so it is the worse of the two.

**What still wants deciding, and it is narrow.** Making height-0 rewinds work changes *cannot tell*
into a real verdict for headers that fork at genesis. That is strictly more verification, never
less — it can only turn a non-answer into valid or invalid. Worth an explicit yes, not a redesign.

**Why it matters beyond this test.** Regtest chains start at genesis and `setup_clean_chain = True`
is common, so "two nodes mine competing chains from genesis" is a routine functional-test shape,
not an exotic one. On a real network a fork at genesis is absurd; on regtest it is Tuesday.

**The blast radius is wider than competing chains — measured, run 23.** `ctam_mining_flows`'s
fast-forward scenario has no fork in it at all. It replays each dumped block onto a CTAM branch,
commits the trunk to that block, then submits the block to a second node. The very first
`submitblock` fails:

```
ctam-state-mismatch: CTAM has no retained verification lineage
                     for the requested header parent (-25)
```

node2's log shows exactly one `submitblock` for the whole run, so this is block **height 1** —
whose parent is genesis at height 0. Nothing exotic is happening; the node simply cannot name the
zero state as a parent state, which is this category's condition stated without a fork.

`rpc_blockchain`'s `_test_verificationprogress` fails on the same string from `submitheader`. So
category I is not "13 competing-chain tests"; it is *any path that needs genesis as a parent
state*, and the plumbing fix above would take those with it. That materially raises what the fix
buys.

### J — `p2p_node_network_limited.py` block sync times out — **fixed**

Was a category-B failure (`rewind history for 291 steps`). Fixes 2 and 4 closed it; both variants
pass in run 5 at 95s/94s. The four remaining `Block sync timed out after 60s` failures
(`p2p_v2_transport`, `rpc_getblockfilter`, `rpc_invalidateblock`, `wallet_orphanedreward`) are
filed under category I, not here — each drives nodes onto competing chains first.

### M — the runner's own scheduling — **fixed**

Not a test failure; the reason run 3 died. Covered under "Scheduling" above: `--jobs` now defaults
to 1, and `--test-timeout` time-boxes each test at 600s and reaps the processes a killed test
leaves behind.

### N — reject reason, or reject *stage*, changed — **open, 5 tests**

`feature_cltv` and `feature_dersig` expect `bad-version(0x…)`; `mining_basic` gets `high-hash`
where it expected `bad-blk-length`; `mining_mainnet` gets `bad-diffbits` where it expected
acceptance; `p2p_mutated_blocks` expects a disconnect that no longer happens.

**Shared cause.** A block message carries no id, so the node anchors and hashes the header before
the block enters any id-keyed map. Checks that used to run inside `ProcessNewBlock` — the proof of
work above all — now run in that header pass. So a block with two things wrong with it now reports
the *header* problem, where it used to report the body problem, and a block turned away in the
header pass never reaches `AcceptBlock` at all.

Each needs deciding individually: is the new reason the right one to report, or did an ordering
change lose a check the test was there to protect? Mechanical to fix, not mechanical to fix
*correctly*, so they are not batch-edited here.

**`p2p_mutated_blocks` is the one to look at first**, because it is not a message-string question.
It asserts that an unrequested block naming an unknown parent gets the peer disconnected. It no
longer does: the block-message path routes through `ProcessNewBlockHeaders`, which returns
`BLOCK_MISSING_PREV`, and `MaybePunishNodeForBlock()` deliberately does not punish that —
"Missing ancestry says nothing about header validity. An unanchored header has no CTA id, so
request ancestry and never punish its sender" (`src/net_processing.cpp:1801`). That rule is right
for *headers*. Whether it should also cover an unsolicited *block* — where Core's disconnect is an
anti-DoS measure rather than a validity judgement — is a policy question, and inverting the
assertion would decide it silently. Left failing on purpose.

### O — hard-coded hash and size fixtures — **2 fixed, 1 partial, 4 open**

Run 18 gave all eight a fresh run and they turn out not to be one category at all. Only two were
the simple "regenerate a constant" job the heading promised.

**Fixed.**

- **`rpc_dumptxoutset`** (fix 21) — two constants moved, `base_hash` and the snapshot file's
  sha256. Both were confirmed reproducible across two runs before being written down, since a
  constant that is not actually deterministic should not be asserted at all. Worth noting what did
  **not** move: `txoutset_hash` was already correct. Only the block-id-derived values changed,
  which is the expected blast radius and a small piece of evidence that nothing else drifted.
- **`wallet_importdescriptors`** (fix 22) — the old genesis id `d5d89b21…` baked into an expected
  `Rescan started from block …` log line. Reads it from the node now, as `interface_rpc` does.

**Partly fixed: `rpc_blockchain`** (fix 23). `assert_hexblock_hashes` re-derived the id as
`hash256(block[:160])` — SHA256d of the first 80 bytes. Under GIP-0003 no amount of hashing the
bytes reproduces an id, and the header is 119 bytes rather than 80. The check's actual purpose is
that the hex blob starts with this block's header, so it now compares `block[:238]` against the
header the node serves. That carried it from `_test_getblock` all the way to
`_test_verificationprogress`, where it hits something new:

```
submitheader → ctam-state-mismatch: CTAM has no retained verification lineage
               for the requested header parent (-25)
```

The parent here **is the active tip**, which should be the cheapest case CTAM has. That points at
the trunk not sitting where the tip is, after a sequence this test does earlier: restarts with
`-stopatheight` and `-prune`, then a two-hour mocktime jump. Same family as **O-09**, and not a
fixture — left open and not edited from the test side.

**Open, and none of them a one-line constant:**

| Test | What it actually needs |
|---|---|
| `rpc_getblockstats` | ~~Canned Core-era chain~~ **fixture layer fixed (fix 25)**; now blocked on the shared `submitheader` lineage failure, STATUS **O-10**. |
| `ctam_mining_flows` | ~~Stale dump~~ **fixed (fix 24)** — and it was hiding category I underneath. See below. |
| `rpc_scanblocks` | `not(13006 == 320712)`. The test needs a scriptPubKey that *collides* with the genesis coinbase's under BIP158 ranged hashing, and the constant `false_positive_spk` was ground against Core's genesis hash. BNG's genesis id is different, so the collision no longer holds. Fixable by searching for a new colliding spk — the range makes that about a million tries — but it is a computation, not a copy-paste. |
| `rpc_getblockfrompeer` | `assert_equal(pruneheight, 248)`, got 216. A prune boundary depends on how blocks pack into files, which BNG's larger headers change. Wants deciding whether the exact height is worth asserting at all, or only that pruning happened. |

---

## Already fixed before this work started

Recorded so they are not re-diagnosed:

- **Regtest bech32 HRP.** `test_framework/address.py` and `segwit_addr.py` encode for `bngr`, not
  Core's `bcrt`. [`fixes/functional.md`](fixes/functional.md) still describes this as open; it is
  not. The shared chain-cache bootstrap builds.
- **`CBlock.solve()`** routes through `ctam_block_solver.solve_ctam_block()` with no SHA256d
  fallback, and `invalidate_work()` exists for tests that want a `high-hash` rejection.
