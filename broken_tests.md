# Broken design

1. [ ] Missing client-facing documentation for the CTAM server -> write it under `doc/ctam/`

    -> (a) The REST API *is* documented, but scattered across
       `doc/bng/gip/implemented/GIP-0004-ctam-rest-mining-interface/**` (11 files), whose README
       explicitly declines to freeze endpoints or payloads. There is no single reference.
       Consolidate into `doc/ctam/`, next to
       [ctam-branches-vs-trunk.md](doc/ctam/ctam-branches-vs-trunk.md).

       Note the two surfaces differ, and the doc should cover the daemon's, not just Core's:
       [ctam_client.cpp](src/crypto/ctam_client.cpp) calls 11 endpoints (DTOs in
       [ctam_client.h](src/crypto/ctam_client.h)) — authoritative for *what Core uses* — while the
       daemon also serves explicit branch management (`POST /branches`,
       `POST /branches/:key/clone`, `GET /branches`) that the C++ client never touches.

    -> (b) Scope: the daemon **as an interface, from the caller's side** — the API contract and the
       state semantics of each call. Explicitly *not* in scope: how the Rust daemon
       implements any of it.

    -> (c) The heart of the doc is CTAM's **stateful transactional model**. Two layers, and the doc
       needs both:

       - **calls** — the 11 REST endpoints, each an indivisible request the daemon serves;
       - **state transitions** — what a caller actually performs, composed from a sequence of calls.

       **The state is the trunk.** *Stateful* because the daemon carries it across calls: the same
       request is not a pure function of its arguments, and can answer differently depending on
       where the trunk sits. A transition that ends by updating the trunk is a **mutation**, and
       `commit` is the only call that performs one — everything else lands on a branch, and
       **branch state is ephemeral (anything not committed can be lost)**.

       *Transactional* is the analogy, not the mechanism, and the doc should say so in a note
       rather than build the vocabulary on it: the discipline is a database's — work accumulates
       unobserved on a branch, one explicit commit makes it durable, anything else is rolled back
       by simply being dropped — but CTAM has no transaction object, no isolation levels and no
       abort call. There are only branches and the one commit that folds a branch into the trunk.

       So name the transitions by how they end:

       | State transition | Calls | Branch ends as | Trunk |
       |---|---|---|---|
       | verify and forget | `POST /crypto/cta_sha256`, `keep_branch=false` | discarded — rolled back | unchanged |
       | verify and keep | `POST /crypto/cta_sha256`, `keep_branch=true` | open — retained under `branch_key`, extendable, still ephemeral, but can be used for many hash sum calculations in sequence | unchanged |
       | verify and commit | the above + `POST /branches/{key}/commit` | consumed — folded into the trunk | **mutated** |

       Callers pick by situation: header pre-validation and fork/reorg evaluation forget;
       speculative or multi-block work keeps; **only mining and connecting the active tip mutate**
       (see [ctam-branches-vs-trunk.md](doc/ctam/ctam-branches-vs-trunk.md)).

    -> Both layers are **causally ordered**, and the doc must say so plainly — this is where
       callers get it wrong:

       - **Across the trunk — linear.** Commits are strictly sequential. A branch records
         `parent = trunk_key` when forked; commit requires `parent == trunk_key`, then advances
         `trunk_key`, which **instantly orphans every sibling forked from the old generation**.
         Orphans cannot be committed. So concurrent candidate branches race, and at most one is
         adoptable per generation.
       - **Within a branch — chained.** A branch is not one hash, it is a cursor. `cxor_count`
         accumulates and `last_ctx_seed` carries the sliding-window seed forward, so successive
         headers chain on a branch exactly as blocks chain on the trunk. One branch verifies N
         headers ahead of the tip, in order, and that order is load-bearing.

       So "verify and keep" is really *keep to extend*. State the hazard explicitly: nothing blocks
       `cxor` on an orphaned branch, but doing so silently applies the overlay over the wrong trunk
       generation.

    -> Then, per state transition: which Core call sites drive it (`CBlockHeader`/`CBlockIndex`
       validation, [ctam_sync.cpp](src/node/ctam_sync.cpp), [ctam_miner.cpp](src/node/ctam_miner.cpp)),
       how trunk state is kept in sync with the active chain, and CTAM's role in BNG's PoW model
       relative to Core's existing validation and networking paths. This is what clarifies
       component responsibilities and guides future development.

2. [ ] Cheap, stateless anti-DoS pre-filter for a batch of headers received from a peer

    ->  `HasValidProofOfWork()` ([validation.cpp:4158](src/validation.cpp#L4158)) is
        called from `PeerManagerImpl::CheckHeadersPoW()` ([net_processing.cpp:2482](src/net_processing.cpp#L2482)) as a cheap anti-DoS pre-filter
    -> But this needs some serious redesign based on : doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/HasValidProofOfWork-vs-ContextualCheckBlockHeader.md

3. [ ] Confused identity hash vs PoW hash in CTAM header verification

    -> mainly see `doc/bng/gip/accepted/GIP-0003/identity-hash-vs-pow-hash.md` for GetHash() vs 
      CtamMiningBackend::VerifyHeader() confusion, and the resulting `Misbehaving: invalid header received` in `wallet_basic.py` and other tests.


    -> `CheckCtamProofOfWork()` ([validation.cpp:107](src/validation.cpp#L107)) →
       `CtamMiningBackend::VerifyHeader(header, pindexPrev->nHeight,
       pindexPrev->GetBlockHash())` ([ctam_miner.cpp:284](src/node/ctam_miner.cpp#L284))
       calls `RequireCtamTrunkState(status, expected_trunk_height,
       expected_trunk_hash, ...)`, which demands the CTAM daemon's **trunk sit
       exactly at `pindexPrev`**. The digest replay is against the live trunk, so
       that precondition is real, not incidental.

    -> But the trunk only advances on `BlockConnected`
       (`CtamNodeSync::CommitConnectedBlock`, [ctam_sync.cpp:153](src/node/ctam_sync.cpp#L153)).
       So the precondition holds **only for a header that extends the currently
       committed trunk position by exactly one block**. Every other case fails,
       returns `false`, and is reported as `high-hash` → `Misbehaving: invalid
       header received -> this needs to be revisited once ctam operational model and stateful operations are completely understood and documented in `doc/ctam/`.

---

# Broken functional tests (2026-07-21)

TODO checklist of currently-broken tests, so they're tracked in one place instead of
being re-discovered from scratch each time someone runs the suite. Check an item off
once it passes again in a plain `./run-all-tests.sh functional-python-tests` run; if the fix changes the root cause analysis, update the linked doc too.


Source: dangling test datadirs left behind by a full `test_runner.py` run at
`/var/folders/yt/lgdbd1v50jj3yhvj3d7504140000gn/T/test_runner_₿_🏃_20260721_005030/`.
`test_runner.py` only keeps a test's tmp dir when the test **fails**, so the
170 directories there are exactly the 170 failing functional tests from that
run. Directory name = `<test_file_without_.py>_<port>`; the actual test file
is `test/functional/<test_file_without_.py>.py`.

This file is the working checklist for fixing them one at a time. Status of
each item starts as `[ ]` (hinted from the old run, not yet re-verified) and
flips to `[x]` only once: (a) re-run on current tree confirms it still fails,
(b) a hypothesis was written down, (c) a fix was implemented, (d) the test
passes after the fix, and a short report was posted for it.

## Methodology going forward

1. Re-run every test below on the current tree to confirm it still fails
   (some may already be fixed incidentally, some may be new).
2. Fix in root-cause-bucket order, not alphabetical order: bucket A and E/F
   below look systemic (one shared bug could clear dozens of tests at once).
   Re-run the whole bucket after each systemic fix to see what falls out.
3. For each individual test (or the first representative of a bucket):
   state a hypothesis for the root cause, implement the fix, re-run to
   confirm green, then report before moving to the next.

## Root-cause buckets (from the old run, needs re-verification)

| Bucket | Count | Symptom |
|---|---|---|
| A | 54 | `FailedToStartError` — bitcoind exits during init: "Failed to align CTAM trunk state to the active chain: Could not connect to CTAM REST service at 127.0.0.1:8080" |
| B | 44 | `AssertionError: Block sync timed out after 60s` |
| C | 4  | `getblocktemplate` RPC "returned incorrect type" (authproxy internal bug) |
| D | 6  | bech32 HRP mismatch in assertions: expected `bcrt1...`, got `bngr1...` (or vice versa) |
| E | 18 | `assert (all([len(x.getpeerinfo()) for x in rpc_connections]))` fails in `sync_all`/`connect_nodes` — a node has zero peers |
| F | 15 | `assert self.is_connected` fails in `P2PInterface` — a raw p2p test connection drops/never establishes |
| Z | 29 | Everything else — distinct per-test issues, many look like genuine BNG/GIP-0003 consensus or RPC-shape changes |

Buckets A, E, F smell related (CTAM daemon / node connectivity), and B may
be downstream of E/F (blocks can't sync if peers aren't connected). Bucket D
matches the known [[bng-regtest-bech32-hrp-mismatch]] issue. Confirm/deny
these relationships empirically before assuming one fix clears a whole
bucket.

---

## Bucket A — CTAM REST connect failure at node startup (54)

**Root cause found and fixed 2026-07-21.** `BitcoinTestFramework.add_nodes()`
auto-provisioned each node's CTAM daemon by injecting `-ctamresturl=...`
into that node's `extra_args`. `TestNode.start(extra_args=...)` only falls
back to the node's stored `extra_args` when the caller passes *no* args —
and a large fraction of Core's functional tests call
`self.start_node(i, extra_args=[...])` / `self.restart_node(i,
extra_args=[...])` with a custom, one-off args list (a normal, common
pattern for restart-with-different-flags scenarios). Every such call
silently discarded the provisioned CTAM url, so the node fell back to
bitcoind's hardcoded default `127.0.0.1:8080`, where nothing was listening.
Fix: inject `ctamresturl=...` into the node's `extra_conf` (written once
into `bitcoin.conf` at datadir-init time) instead of `extra_args`, mirroring
the existing `bind_to_localhost_only` → `extra_confs` pattern two lines
above it in the same function — config-file settings survive every future
`start()`/`restart_node()` call regardless of what `extra_args` that call
passes. See `test/functional/test_framework/test_framework.py`,
`add_nodes()`.

Verified by re-running all 51 distinct Bucket-A test files (`-j 6`): 37
now pass outright. The remaining ones split into two groups, both no
longer bucket-A issues:

- **Tests that blow away/rewrite their own `bitcoin.conf` or datadir**,
  which un-does the config-file injection same as it undoes everything else
  written at init time — `feature_blocksdir` (`shutil.rmtree()`s the datadir
  and calls `initialize_datadir()` directly, bypassing `TestNode`) and
  `feature_config_args` (`util.write_config()` fully overwrites the conf
  file for several chain-selection sub-tests). These need a small
  test-specific fix (re-provision CTAM after the conf/datadir reset) — not
  yet done, tracked below.
- **Tests that now start up fine and fail on real, distinct bugs further
  into the test** — these have graduated out of bucket A into whatever
  their actual symptom is (bucket B `Block sync timed out`, or a bucket-Z
  style assertion). Moved to bucket Z below with their new symptom; the
  `[x]` here just means "no longer a bucket-A CTAM-connect failure".

1. [x] feature_addrman — passes
2. [x] feature_anchors — passes
3. [x] feature_asmap — passes
4. [ ] feature_assumeutxo — now `CTAM trunk height 203 does not match expected BNG height 204 (-32603)`, moved to bucket Z
5. [ ] feature_assumevalid — now `AssertionError: Predicate ''''`, moved to bucket Z
6. [ ] feature_blocksdir — still CTAM-connect-refused; test rebuilds its datadir directly via `initialize_datadir()`, bypassing the conf-file fix. Needs its own fix.
7. [x] feature_blocksxor — passes
8. [ ] feature_config_args — still CTAM-connect-refused on `test_testnet3_deprecation_msg`; earlier `test_acceptstalefeeestimates_arg_support` sub-test fully overwrites bitcoin.conf via `util.write_config()`, wiping the injected line. Needs its own fix.
9. [x] feature_discover — passes
10. [ ] feature_init — now `AssertionError: [node 0] bitcoind should have exited within 60s with expected error Corrupted block database detected.`, moved to bucket Z
11. [x] feature_logging — passes
12. [x] feature_maxuploadtarget — passes
13. [x] feature_port — passes
14. [ ] feature_presegwit_node_upgrade — now `AssertionError: not(0 == 4)`, moved to bucket Z
15. [x] feature_proxy — passes
16. [ ] feature_reindex — now `AssertionError: not(0 == 3)`, moved to bucket Z
17. [ ] feature_reindex_init — now `AssertionError: not(0 == 200)`, moved to bucket Z
18. [x] feature_reindex_readonly — passes
19. [x] feature_settings — passes
20. [x] feature_startupnotify — passes
21. [x] feature_uacomment — passes
22. [x] interface_bitcoin_cli — passes
23. [x] mempool_dust — passes
24. [ ] mempool_ephemeral_dust — now `Block sync timed out after 60s`, moved to bucket B
25. [x] mempool_expiry — passes
26. [x] mempool_sigoplimit — passes
27. [x] mempool_truc — passes
28. [ ] mining_prioritisetransaction — now `getblocktemplate returned incorrect type`, moved to bucket C
29. [x] p2p_addr_relay — passes
30. [x] p2p_blocksonly — passes
31. [x] p2p_dns_seeds — passes
32. [x] p2p_feefilter — passes
33. [x] p2p_initial_headers_sync — passes
34. [x] p2p_orphan_handling — passes
35. [x] p2p_permissions — passes
36. [x] p2p_sendtxrcncl — passes
37. [ ] p2p_tx_download — now a different bare `AssertionError`, moved to bucket Z (needs closer look)
38. [ ] rpc_blockchain — now `TestBlockValidity failed: time-too-new, block timestamp too far in the future (-1)`, moved to bucket Z
39. [ ] rpc_blockchain (second parameterization) — same as above
40. [x] rpc_help — passes
41. [x] rpc_misc — passes
42. [x] rpc_packages — passes
43. [x] rpc_setban (first parameterization) — passes
44. [x] rpc_setban (second parameterization) — passes
45. [x] rpc_users — passes
46. [x] tool_wallet — passes
47. [ ] wallet_assumeutxo — now `high-hash (-25)`, moved to bucket Z
48. [ ] wallet_backup — now `Block sync timed out after 60s`, moved to bucket B
49. [x] wallet_crosschain — passes
50. [x] wallet_fallbackfee — passes
51. [x] wallet_fast_rescan — passes
52. [x] wallet_multiwallet (first parameterization) — passes
53. [x] wallet_multiwallet (second parameterization) — passes
54. [ ] wallet_reindex — now `AssertionError: not(0 == 50)`, moved to bucket Z

## Bucket B — Block sync timed out after 60s (44)

**Root cause diagnosed 2026-07-21, fix paused pending review (not yet applied
to source).** Reproduced via `wallet_basic.py`: node0/node2 log `[net]
Misbehaving: peer=0: header with invalid proof of work` right after the
miner (node1) relays a batch of newly generated blocks as one `headers`
message, and then never catch up.

The failing check is `HasValidProofOfWork()` ([validation.cpp:4158](src/validation.cpp#L4158)),
called from `PeerManagerImpl::CheckHeadersPoW()` ([net_processing.cpp:2482](src/net_processing.cpp#L2482))
as a cheap anti-DoS pre-filter before a received `headers` batch is
processed further. It still runs the **legacy Bitcoin Core check**:
`CheckProofOfWork(header.GetHash(), header.nBits, ...)` — i.e. does the
header's own plain SHA256d hash satisfy the target implied by its own
`nBits`. That relationship has nothing to do with BNG's actual
proof-of-work: `node/ctam_miner.cpp` never searches for a nonce that
satisfies this; it only requires the CTAM daemon's digest to satisfy
`DigestMeetsTarget()` (`ctam_miner.cpp:57`). So `header.GetHash()` here is
essentially random relative to `nBits`. On regtest's permissive `powLimit`
that's roughly a coin flip per header — a single header can pass by luck
(why height=1 always succeeds), but a batch of ~100 headers (typical after
one fast `generatetoaddress`) has essentially a 0% chance of *all* passing
`std::all_of`, so the whole batch — and the peer — gets punished.

The real, state-aware BNG check already exists and runs correctly
downstream: `ContextualCheckBlockHeader()` calls `CheckCtamProofOfWork()` →
`CtamMiningBackend::VerifyHeader()` ([validation.cpp:4235](src/validation.cpp#L4235)/[:107](src/validation.cpp#L107)),
once `pindexPrev` is known — `CheckBlockHeader()`'s own comment says as
much: *"CTAM-backed proof-of-work is state-sensitive and is checked once
the previous block index is known in ContextualCheckBlockHeader()."*
`HasValidProofOfWork()` is a separate, stateless, earlier gate that was
apparently never updated for BNG's PoW model when it was introduced — and
structurally *can't* be made correct without state (CTAM's digest depends
on the local daemon's live trunk/context, not just header bytes), unlike
Core's original nBits-only check which is legitimately stateless.

**Fix implemented 2026-07-21** (after review): rather than neutralizing
`HasValidProofOfWork()`, it now does the equivalent of
`ContextualCheckBlockHeader`'s cheap, stateless AND-check — each header's
`nBits` *and* `nMajorWorkCtxSize` must match what the current epoch demands
— instead of the broken legacy hash check. Since `GetNextWorkRequired()`/
`GetNextCtamMajor()` need a real `CBlockIndex*` (for `GetAncestor()`
retarget lookback), the batch is walked against a short-lived synthetic
`CBlockIndex` chain seeded from the batch's real, already-known parent
(looked up once under `cs_main` at the call site), reusing those two
functions unmodified so this can't drift from the authoritative per-header
check. If the parent isn't known at all, the pre-filter is a no-op (the
existing per-header path already rejects with `prev-blk-not-found`
regardless). See:
- [`src/validation.h:432`](src/validation.h#L432) /
  [`src/validation.cpp:4158`](src/validation.cpp#L4158) —
  `HasValidProofOfWork()`, new `chain_start` parameter + synthetic-chain
  walk.
- [`src/net_processing.cpp:2482`](src/net_processing.cpp#L2482) —
  `CheckHeadersPoW()`, threads `chain_start` through.
- [`src/net_processing.cpp:2853`](src/net_processing.cpp#L2853) —
  call site, looks up the real parent via
  `m_blockman.LookupBlockIndex(headers[0].hashPrevBlock)`.
- Design record + intended test coverage (energy-only, memory-only, and
  both-wrong-simultaneously headers from a peer):
  [`tests/01-p2p-mismatched-difficulty-headers-test.md`](doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/tests/01-p2p-mismatched-difficulty-headers-test.md)
  (not yet automated).

This does **not** verify the real CTA-SHA256 digest — that's inherently
state-sequential (needs the local CTAM daemon's trunk replayed up to each
header's own parent) and stays exactly where it was, in
`ContextualCheckBlockHeader`/`CheckCtamProofOfWork`, running unconditionally
for every header regardless of what this pre-filter decides.

**Verified against `wallet_basic.py` (4-node test):** progressed much
further than before (mining, `gettxout`, `sendmany` all pass now; 3 of the
4 nodes converge correctly on a later `sync_all()`), confirming the fix
works for the mainline case. What remains is a second, deeper bug, now
root-caused — see below.

### B2 — CTAM header verification only works one block past the trunk

**Root cause found 2026-07-21. Not fixed; needs a design decision.**

`CheckCtamProofOfWork()` ([validation.cpp:107](src/validation.cpp#L107)) →
`CtamMiningBackend::VerifyHeader(header, pindexPrev->nHeight,
pindexPrev->GetBlockHash())` ([ctam_miner.cpp:284](src/node/ctam_miner.cpp#L284))
calls `RequireCtamTrunkState(status, expected_trunk_height,
expected_trunk_hash, ...)`, which demands the CTAM daemon's **trunk sit
exactly at `pindexPrev`**. The digest replay is against the live trunk, so
that precondition is real, not incidental.

But the trunk only advances on `BlockConnected`
(`CtamNodeSync::CommitConnectedBlock`, [ctam_sync.cpp:153](src/node/ctam_sync.cpp#L153)).
So the precondition holds **only for a header that extends the currently
committed trunk position by exactly one block**. Every other case fails,
returns `false`, and is reported as `high-hash` → `Misbehaving: invalid
header received`:

1. **Headers-first batch sync.** `AcceptBlockHeader` runs over the whole
   `headers` batch before any block body is downloaded or connected, so the
   trunk never moves during the batch. Header #1 verifies; header #2 needs
   the trunk at height 1, gets height 0, dies.
2. **Any header on a branch the trunk isn't on** — competing forks, reorgs,
   a node that mined its own fork while partitioned.

Both reproduced on the current tree:

- `wallet_basic.py` — node3 joins late, gets one 211-header batch
  (`received: headers (24477 bytes)`), makes exactly **two** `VerifyHeader`
  calls and fails the second with `CTAM status is missing bng_height;
  cannot prove trunk state matches BNG chain prefix` (that message is just
  case 1 at the genesis boundary: `expected_height` is 1, so the
  `IsCtamZeroBlockState` shortcut doesn't apply and the still-zeroed trunk
  has no `bng_height`). Node3 then never syncs → `Block sync timed out
  after 60s`. **This supersedes the earlier `IsCtamZeroBlockState` /
  `trunk_key` diagnosis, which was wrong** — `resize_context()` in the CTAM
  daemon does not touch `trunk_key`, and the trunk really is at the zero
  state here.
- `rpc_getchaintips.py` — case 2. Nodes are partitioned, each mines its own
  fork, then reconnect: node1 logs `CTAM trunk height 210 does not match
  expected BNG height 200`, node2 `CTAM trunk height 220 does not match
  expected BNG height 200`.

**This means the "CTAM trunk desync" bug tracked separately below is not a
separate bug** — `CTAM trunk height X does not match expected BNG height Y`
(mempool_reorg, wallet_orphanedreward, mempool_resurrect,
feature_assumeutxo, mempool_ephemeral_dust) is the same root cause seen
from case 2. Likewise the answer to the open perf-vs-correctness question
for the remaining bucket-B timeouts is **correctness**, not slowness.

Why the suite mostly works anyway: `generatetoaddress` connects and
announces blocks one at a time, so peers connected from the start receive
single-header announcements and stay exactly one block ahead of their
trunk. Only late joiners, reconnects and forks hit the broken paths.

The design note
[reorg-n-ctam-orchestration.md](doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/reorg-n-ctam-orchestration.md#L152)
already fixes the shape of the answer — *"verify with `keep_branch=false`
at header check (unchanged); commit only when the block becomes the active
tip"* — but it assumes header checks always happen at the tip, which
headers-first sync breaks. Resolving this needs a decision about where CTAM
proof verification lives (header acceptance vs. block connection), so it is
parked here rather than patched.



1. [ ] feature_bip68_sequence
2. [ ] feature_coinstatsindex
3. [ ] feature_fee_estimation
4. [ ] feature_minchainwork
5. [ ] feature_segwit (first parameterization)
6. [ ] feature_segwit (second parameterization)
7. [ ] interface_rest
8. [ ] mempool_package_rbf
9. [ ] mempool_packages
10. [ ] mempool_reorg
11. [ ] p2p_1p1c_network
12. [ ] p2p_blockfilters
13. [ ] p2p_compactblocks_hb (first parameterization)
14. [ ] p2p_compactblocks_hb (second parameterization)
15. [ ] p2p_ibd_txrelay
16. [ ] p2p_net_deadlock
17. [ ] p2p_node_network_limited (first parameterization)
18. [ ] p2p_node_network_limited (second parameterization)
19. [ ] p2p_segwit
20. [ ] p2p_sendheaders
21. [ ] rpc_createmultisig
22. [ ] rpc_getchaintips
23. [ ] rpc_psbt
24. [ ] rpc_rawtransaction
25. [ ] wallet_abandonconflict
26. [ ] wallet_address_types
27. [ ] wallet_avoid_mixing_output_types
28. [ ] wallet_balance
29. [ ] wallet_basic
30. [ ] wallet_bumpfee
31. [ ] wallet_change_address
32. [ ] wallet_fundrawtransaction
33. [ ] wallet_groups
34. [ ] wallet_hd
35. [ ] wallet_importdescriptors
36. [ ] wallet_importprunedfunds
37. [ ] wallet_keypool_topup
38. [ ] wallet_labels
39. [ ] wallet_listreceivedby
40. [ ] wallet_listsinceblock
41. [ ] wallet_listtransactions
42. [ ] wallet_orphanedreward
43. [ ] wallet_send
44. [ ] wallet_signrawtransactionwithwallet

## Bucket C — getblocktemplate "returned incorrect type" (4)

1. [ ] feature_nulldummy
2. [ ] mining_getblocktemplate_longpoll
3. [ ] p2p_compactblocks
4. [ ] p2p_mutated_blocks

## Bucket D — bech32 HRP mismatch, bcrt1 vs bngr1 (6)

1. [ ] rpc_decodescript — `not(bcrt1pfeesnyr2tx == bngr1pfeesmhajpw)`
2. [ ] rpc_deriveaddresses (first parameterization)
3. [ ] rpc_deriveaddresses (second parameterization)
4. [ ] rpc_generate
5. [ ] wallet_signer
6. [ ] wallet_taproot

## Bucket E — sync_all/connect_nodes: a node has zero peers (18)

1. [ ] example_test
2. [ ] feature_maxtipage
3. [ ] feature_notifications
4. [ ] feature_rbf
5. [ ] mempool_persist
6. [ ] mempool_unbroadcast
7. [ ] p2p_v2_transport
8. [ ] rpc_getblockfilter
9. [ ] rpc_getblockfrompeer
10. [ ] rpc_invalidateblock
11. [ ] rpc_scanblocks
12. [ ] rpc_txoutproof
13. [ ] wallet_conflicts
14. [ ] wallet_reorgsrestore
15. [ ] wallet_transactiontime_rescan
16. [ ] wallet_txn_clone
17. [ ] wallet_txn_doublespend (first parameterization)
18. [ ] wallet_txn_doublespend (second parameterization)

## Bucket F — raw P2PInterface never connects / drops (15)

1. [ ] feature_block
2. [ ] feature_csv_activation
3. [ ] feature_versionbits_warning
4. [ ] p2p_compactblocks_blocksonly
5. [ ] p2p_eviction
6. [ ] p2p_fingerprint
7. [ ] p2p_ibd_stalling (first parameterization)
8. [ ] p2p_ibd_stalling (second parameterization)
9. [ ] p2p_invalid_block
10. [ ] p2p_invalid_messages
11. [ ] p2p_invalid_tx (first parameterization)
12. [ ] p2p_invalid_tx (second parameterization)
13. [ ] p2p_outbound_eviction
14. [ ] p2p_unrequested_blocks
15. [ ] p2p_v2_encrypted

## Bucket Z — distinct per-test issues (29)

1. [ ] feature_abortnode — `AssertionError: Predicate ''''`
2. [ ] feature_cltv — `not({'active': False, ...} == {'active': True, ...})`
3. [ ] feature_dersig — expected log message about `bad-version(0x00000002)` not found
4. [ ] feature_loadblock — no exception text captured, needs a closer look
5. [ ] feature_remove_pruned_files_on_startup — `not(6 == 4)`
6. [ ] feature_signet — `generatetoaddress` RPC timed out after 30s
7. [ ] feature_taproot — `not(0 == 1)`
8. [ ] interface_http — `not(bad-major-work-ctx-size == high-hash)` (GIP-0003 reject-reason wording?)
9. [ ] interface_rpc — batch JSON-RPC response key order/shape mismatch
10. [ ] mempool_resurrect — `CTAM trunk height 201 does not match expected BNG height 200 (-32603)`
11. [ ] mempool_updatefromblock — `not(25 == 100)`
12. [ ] mining_basic — `TestBlockValidity failed: time-too-new, block timestamp too far in the future (-1)`
13. [ ] mining_mainnet — `not(bad-diffbits == None)`
14. [ ] mining_template_verification — `not(high-hash == bad-txns-inputs-missingorspent)`
15. [ ] p2p_disconnect_ban (first parameterization) — `not(1 == 2)`
16. [ ] p2p_disconnect_ban (second parameterization) — `not(1 == 2)`
17. [ ] p2p_headers_sync_with_minchainwork — expected log "Synchronizing blockheaders, height: 14" not found
18. [ ] rpc_dumptxoutset — UTXO set hash mismatch (two different hex hashes)
19. [ ] rpc_getblockstats — `Target block height 101 after current tip 0 (-8)`
20. [ ] rpc_invalid_address_message — Bech32 error message wording mismatch
21. [ ] rpc_net (first parameterization) — `not(1 == 2)`
22. [ ] rpc_net (second parameterization) — `not(1 == 2)`
23. [ ] rpc_preciousblock — `assert node_dest.submitblock(blockdata) in (None, 'inconclusive')`
24. [ ] rpc_validateaddress — Bech32 error message wording mismatch (checksum vs generic)
25. [ ] tool_signet_miner — `contrib/signet/miner generate` subprocess exits non-zero
26. [ ] tool_utils — `assert not data_mismatch and not formatting_mismatch`
27. [ ] wallet_anchor — `not(False == True)`
28. [ ] wallet_create_tx — `TestBlockValidity failed: time-too-new, block timestamp too far in the future (-1)`
29. [ ] wallet_resendwallettransactions — expected log "resubmit 1 unconfirmed transactions" not found

---

## Notes for fix pass

- [[gip-0003-one-ctam-daemon-per-node]] — bucket A's "Could not connect to
  CTAM REST service at 127.0.0.1:8080" is worth checking against
  `test/ctam/ctam_server_bootstrap.py` / `CTAM_SERVER_MODE=auto` — the
  auto-provisioned per-node CTAM daemon may not be getting its port threaded
  through to these specific test invocations, or the daemon isn't up yet
  when the node starts.
- [[bng-regtest-bech32-hrp-mismatch]] — bucket D is the known "bcrt1" (Core
  hardcoded) vs "bngr1" (actual BNG regtest hrp) mismatch in
  `test_framework`.
- Buckets E/Fct both bottom out in nodes not reaching/keeping a p2p
  connection — worth checking whether this is a timing regression (e.g.
  something now blocks the event loop during/after CTAM startup) before
  treating each test individually.
