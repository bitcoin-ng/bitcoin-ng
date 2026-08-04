# Functional suite tracker — post-`GetPowHash()` block-id change

Working tracker for `./run-all-tests.sh functional-python-tests` after block id became the
CTA-SHA256 digest (`spec/03-block-identity.md`). The C++ suite is green (159/159, including the
chain-rebuild suite added with category G's fix); this file tracks the Python functional suite
from its first post-change run.

Companion to [`header-change-playbook-aka-broken-tests.md`](header-change-playbook-aka-broken-tests.md),
which holds the durable *patterns*. This file holds the *per-test state* and the fix log.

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

## Runs

| # | Date | Scope | Jobs | Result |
|---|---|---|---|---|
| 1 | 2026-08-04 | full suite, baseline | 6 | stopped at 31/280 (~18 min). Killed rather than spend 2.5h on a baseline that categories A–C would invalidate anyway. |
| 2 | 2026-08-04 | targeted re-runs of run-1 failures | 1–6 | see the category tables below |
| 3 | 2026-08-04 | full suite, post-fix | 6 | reached 263/280 in ~21 min, then the machine ran out of memory and the run was killed. **207 results banked: 189 passed, 18 skipped.** Cause of death: `--jobs 6` (see Scheduling). |
| 4 | 2026-08-04 | the 68 tests run 3 never reported | 1 | abandoned at 14/73 — no per-test timeout yet, and `feature_block` was next in the queue |
| 5 | 2026-08-04 | same 68, sequential + time-boxed | 1 | **16 passed, 1 skipped, 56 failed** in 4692s (78 min) |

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
| **I** — competing chains / a fork CTAM cannot rewind to | 13 | `feature_abortnode`, `rpc_preciousblock`, `p2p_unrequested_blocks`, `rpc_getchaintips`, `rpc_generate`, `rpc_txoutproof`, `p2p_ibd_stalling` ×2, `p2p_invalid_block` ×2, `p2p_v2_transport`, `rpc_getblockfilter`, `rpc_invalidateblock`, `wallet_orphanedreward` |
| **N** — reject reason or reject *stage* changed | 5 | `feature_cltv`, `feature_dersig`, `mining_basic`, `mining_mainnet`, `p2p_mutated_blocks` |
| **O** — hard-coded hash or size fixtures | 5 | `rpc_blockchain` ×2, `rpc_dumptxoutset`, `rpc_getblockfrompeer`, `ctam_mining_flows` |
| **H** — assumeutxo fixtures | 2 | `feature_assumeutxo`, `wallet_assumeutxo` |
| time-boxed at 600s, cause not yet read | 3 | `feature_block`, `feature_loadblock`, `tool_signet_miner` |
| not yet triaged | 14 | `feature_assumevalid`, `p2p_blockfilters`, `feature_signet`, `feature_versionbits_warning`, `p2p_compactblocks`, `p2p_sendheaders`, `p2p_invalid_messages`, `p2p_headers_sync_with_minchainwork`, `rpc_createmultisig`, `tool_utils`, `interface_rpc`, `feature_framework_startup_failures`, `wallet_basic`, `feature_csv_activation` |

Two clusters account for **27 of 56**, and both are node behaviour rather than test fallout: G
below, and I below. Nothing further in this suite is worth chasing until those two are decided.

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
still passes. A 12-block reindex rebuilt 12 ids in 4 trunk commits; a 110-block one, 28 commits.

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

**The guard is right, as written.** CTAM's rewind runway walks `committed_branch_stack` backwards
through each entry's `prev_height`/`prev_block_hash` (`ctam/src/state/machine.rs:1244`), and the
*first* commit records `prev_height: parent_metadata.map(…)` where `parent_metadata` is the trunk
state before that commit — `None`, because CTAM's pre-genesis state is unlabelled. The loop breaks
there. The runway genuinely cannot reach height 0; the guard is not being over-cautious.

The Python solver hit the same wall independently and gave up in the same place:
`_materialize_parent()` raises "its fork from CTAM trunk predates the first checkpointed block"
when `common["height"] == 0`.

**This is not "CTAM cannot rebuild that state"** — reset-and-replay from genesis reaches it, which
is what `-ctamverifychain` already does. It is that the *cheap* path cannot express it, and
verification fails closed rather than reaching for the expensive one. Two candidate fixes, both
above a test-level change:

1. label CTAM's zero state so the first commit records a real `prev_height: 0`, which makes the
   runway reach genesis and needs nothing else;
2. fall back to reset-and-replay when the rewind target is height 0.

(1) is the smaller change and the one that fixes both sides at once. Either changes when
verification says *cannot tell* versus derives a digest, so it is consensus-adjacent and wants
deciding on its own merits. Worth a STATUS.md item.

**Why it matters beyond this test.** Regtest chains start at genesis and `setup_clean_chain = True`
is common, so "two nodes mine competing chains from genesis" is a routine functional-test shape,
not an exotic one. On a real network a fork at genesis is absurd; on regtest it is Tuesday.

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

### O — hard-coded hash and size fixtures — **open, 5 tests**

`rpc_blockchain` (both variants), `rpc_dumptxoutset`, `rpc_getblockfrompeer` and
`ctam_mining_flows` compare against constants baked in before ids became digests — block hashes,
a UTXO-set hash, serialized sizes (`not(216 == 248)`, `not(230 == 238)`). Mechanical: regenerate
from a CTAM-mined regtest chain. Grouped with H, which is the same problem in `chainparams.cpp`.

---

## Already fixed before this work started

Recorded so they are not re-diagnosed:

- **Regtest bech32 HRP.** `test_framework/address.py` and `segwit_addr.py` encode for `bngr`, not
  Core's `bcrt`. [`fixes/functional.md`](fixes/functional.md) still describes this as open; it is
  not. The shared chain-cache bootstrap builds.
- **`CBlock.solve()`** routes through `ctam_block_solver.solve_ctam_block()` with no SHA256d
  fallback, and `invalidate_work()` exists for tests that want a `high-hash` rejection.
