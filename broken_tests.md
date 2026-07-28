# Broken design

1. [x] Missing client-facing documentation for the CTAM server -> write it under `doc/ctam/`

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

# Broken functional tests (2026-07-29)

Rewritten against a fresh `./run-all-tests.sh functional-python-tests` run. The
2026-07-21 bucket A–Z checklist that stood here is gone rather than annotated:
it described a 170-failure tree, and the phase D–H work has since moved enough
that its buckets no longer name real groups.

## The run

`test_runner_₿_🏃_20260729_000442`, 4 jobs (the runner default).

| | count |
|---|---|
| passed | 168 |
| **failed** | **42** |
| skipped | 15 |
| reported | 225 of 278 |
| killed in flight | 21 |
| never started | 32 |

**The run did not finish — the machine ran out of memory.** Each node gets its
own CTAM daemon and each daemon holds a multi-GB context, so 4 concurrent jobs
× several nodes each is enough to exhaust 24 GB. The 53 unreported tests below
are therefore *unknown*, not passing. Re-runs should use fewer jobs (`--jobs 2`)
or run a group at a time; the per-group commands below are sized for that.

The tree also carries this session's fixes (see "Fixed this session"), so this
is not a pristine baseline. Where a fix is unverified it says so.

## How to work this list

Fix by **group**, not alphabetically — each group below shares one root cause,
so one fix should clear the group. After a fix, re-run just that group and
update its status here. Groups are ordered by (tests cleared ÷ effort).

---

## Group 1 — bech32 HRP: `bcrt1` vs `bngr1` (10 tests)

BNG regtest's HRP is `bngr`, but `test_framework` and many fixtures still carry
Core's hardcoded `bcrt1`. Purely a test-side constant problem — no node change.
Two sub-cases: literal address mismatches, and Bech32 *error wording*.

Addresses:
1. [ ] rpc_decodescript — `not(bcrt1pfeesnyr2tx == bngr1pfeesmhajpw)`
2. [ ] rpc_deriveaddresses — `not(['bngr1qjqmx…'] == ['bcrt1qjqmx…'])`
3. [ ] rpc_generate — `not(bngr1qw508… == bcrt1qw508…)`
4. [ ] rpc_psbt — `Invalid Bitcoin address: bcrt1qmpwzkuw… (-5)`
5. [ ] wallet_hd — `Invalid Bitcoin address: bcrt1qmevj8zf… (-5)`
6. [ ] wallet_importdescriptors — `Invalid or unsupported Segwit (Bech32) or Base58 encoding. (-5)`
7. [ ] wallet_signer — `not(bngr1qm90ugl… == bcrt1qm90ugl…)`
8. [ ] wallet_taproot — `not(bngr1p6rqemm… == bcrt1p6rqemm…)`

Error wording (the node collapses distinct Bech32 errors into one message):
9. [ ] rpc_validateaddress — expected `Invalid Bech32 checksum`, got `Invalid or unsupported Segwit (Bech32) or Base58 encoding.`
10. [ ] rpc_invalid_address_message — expected `Invalid Bech32 address program size (41 bytes)`, same generic message

See [[bng-regtest-bech32-hrp-mismatch]]. Note 9/10 may be a *node* regression
rather than a test one: decide whether BNG intends to keep Core's specific
Bech32 diagnostics before editing the expectations.

---

## Group 2 — CTAM solver loses its base branch (6 tests) — PARTLY FIXED

All six die inside `CtamBlockSolver`. Four were one race: `_select_base()` read
`GET /status`, then `_materialize_parent()` built a branch from that snapshot —
but the node's own CTAM sync commits on its own schedule, so the trunk moved
and the expectations went stale. `_select_base` caught only
`(JSONRPCException, _ParentNotFound)`, so the `HTTPError` escaped and killed
the test instead of retrying against fresh status.

**Fixed** by splitting `_select_base` into a bounded retry over
`_select_base_once`, treating 404/409/422 from materialize as "this daemon
cannot give you that parent right now" and sweeping the other nodes:

1. [x] example_test — **passes**
2. [ ] feature_versionbits_warning — was `409`; not re-run (never reported in the run)
3. [ ] p2p_sendheaders — still fails, now `no node with a CTAM backend knows parent d50a3ead…` from `test_nonnull_locators`
4. [ ] p2p_compactblocks — still fails, now `no node with a CTAM backend knows parent 58f314ae…` from `test_low_work_compactblocks`

3 and 4 have moved into the same bucket as 5 and 6 below: the retry removed the
raw `HTTPError`, but the parent is genuinely unreachable, so the solve fails
with a clear message instead of an opaque one. That is the honest outcome, not
a fix.

5. [ ] p2p_unrequested_blocks — `cannot materialize parent …: its fork from CTAM trunk … predates the first checkpointed block`
6. [ ] p2p_mutated_blocks — `no node with a CTAM backend knows parent 00…7b` (a fabricated parent; the test builds on a block the node never had)

**What 3–6 need is a decision, not a patch.** These tests deliberately build
blocks on parents that are old (beyond the retained rewind runway), forked, or
outright fabricated. CTAM cannot produce a digest without the parent's state,
so those blocks cannot be *mined* at all. Either:

- the solver grows a way to reach arbitrary ancestors (reset+replay from
  genesis on demand — correct but slow), or
- these tests stop solving blocks whose verdict does not depend on the work.

The second is right at least for the fabricated-parent cases: see
`mining_template_verification.current_tip_test` in group 6, which was fixed
exactly that way and now passes.

---

## Group 3 — node stops answering RPC (7 tests)

An RPC exceeds the 30 s timeout. Always a call that waits on chain state while
CTAM work is in progress. Worth checking whether CTAM mining/verification holds
`cs_main` (or the CTAM trunk mutex) across a REST round-trip.

1. [ ] p2p_node_network_limited --v1transport — `getpeerinfo` > 30 s
2. [ ] p2p_node_network_limited --v2transport — `getpeerinfo` > 30 s
3. [ ] wallet_basic — `getpeerinfo` > 30 s
4. [ ] wallet_listreceivedby — `invalidateblock` > 30 s
5. [ ] rpc_rawtransaction — `generatetoaddress` > 30 s
6. [ ] rpc_getblockfrompeer — `generatetoaddress` > 30 s
7. [ ] mempool_package_rbf — `generatetodescriptor` > 30 s
8. [ ] feature_signet — `generatetoaddress` > 30 s

---

## Group 4 — node or CTAM daemon dies mid-test (6 tests)

`ConnectionResetError` / `RemoteDisconnected` — the process on the other end
went away. Check each for whether it is bitcoind or the CTAM daemon that died,
and whether memory is the cause (see the run note above).

1. [ ] feature_abortnode — `ConnectionResetError: [Errno 54]`
2. [ ] feature_assumevalid — `ConnectionResetError: [Errno 54]`
3. [ ] p2p_v2_transport — `ConnectionResetError: [Errno 54]`
4. [ ] rpc_getblockfilter — `ConnectionResetError: [Errno 54]`
5. [ ] rpc_invalidateblock — `ConnectionResetError: [Errno 54]`
6. [ ] feature_block — `RemoteDisconnected` from `POST /mining`; the CTAM daemon
       died after 1466 mining jobs / 1173 distinct branch keys, 826 s in

On 6: the 826 s is just size (1466 solves at ~0.5–1 s each), not pathology.
Its node log also carries two *production-side* errors worth their own fix:

```
CTAM rewind to height 104 failed, falling back to reset+replay:
  CTAM retained no rewind checkpoint in the segment ending at common ancestor height 104   (x3)
CTAM active-tip repair failed: atomic CTAM reorg pivot did not complete                    (x4)
```

That is the phase F/G segmentation: a reorg target landing mid-segment where no
checkpoint was retained. `node/ctam_sync.cpp`, not a test bug.

---

## Group 5 — CTAM rewind runway / state mismatch (2 tests)

1. [ ] mempool_updatefromblock — `ctam-state-mismatch: CTAM header parent is outside the live rewind runway (-25)`
2. [ ] rpc_preciousblock — `ctam-state-mismatch: CTAM cannot rewind to the requested header parent (-25)`

Same family as the `feature_block` rewind errors in group 4.

---

## Group 6 — legacy Core PoW assumptions (GIP-0003) (5 tests)

BNG's `CheckBlockHeader` ([validation.cpp:3966](src/validation.cpp#L3966)) has
**no work check at all** — only header size, `nMajorWorkCtxSize` and
`nMinorWorkRounds`. CTAM work is state-sensitive and moved to
`ContextualCheckBlockHeader`. Every Core expectation about *which* rejection
comes first is therefore wrong, and `high-hash` is no longer the first answer
to a malformed header.

1. [x] mining_template_verification — **passes**. Two fixes were needed: the
       `expect_submit="high-hash"` override in `nbits_test` (dropped), and
       `current_tip_test`, which set `hashPrevBlock = 123` and then called
       `solve()` — CTAM has no state for a parent that never existed, and
       neither verdict there depends on the work, so it no longer solves.
2. [x] interface_http — **passes**. The 4 MB filler body parses as a header
       with `nMajorWorkCtxSize` 0, so `bad-major-work-ctx-size`, not `high-hash`.
3. [ ] mining_mainnet — `not(bad-diffbits == None)`
4. [ ] mining_basic — `TestBlockValidity failed: time-too-new` (block timestamp)
5. [ ] rpc_blockchain --v1transport / --v2transport — same `time-too-new`
6. [ ] wallet_create_tx — same `time-too-new`

4–6 share one cause: `create_block()` defaults `nTime` to `time.time() + 600`,
and a CTAM solve now takes long enough that the block ages past the 2 h window
in some paths. Check before treating them as consensus problems.

---

## Group 7 — reindex and restart (4 tests)

1. [ ] feature_reindex — `not(0 == 3)`
2. [ ] feature_reindex_init — `not(0 == 200)`
3. [ ] wallet_reindex — `not(0 == 50)`
4. [ ] feature_init — `bitcoind should have exited within 60s with expected error Corrupted block database detected.`

All four are "chain height is 0 after a restart that should have rebuilt it" —
CTAM trunk reconciliation on reindex.

---

## Group 8 — assumeutxo / UTXO snapshots (3 tests)

1. [ ] feature_assumeutxo — `Expected substring not found in error message`
2. [ ] wallet_assumeutxo — `assumeutxo block hash in snapshot metadata not recognized`
3. [ ] rpc_dumptxoutset — UTXO set hash mismatch (`e6bb5580… != 6885775f…`)

Snapshot metadata and hashes are pinned to Core's chain; BNG's differ.

---

## Group 9 — singles, no shared cause yet (8 tests)

1. [ ] tool_signet_miner — **blocked on a chainparams decision, not a bug.**
       `bitcoin-util grind` is now CTAM-backed and verified working (it solves a
       regtest-difficulty header against a live daemon in well under a second).
       The test still fails because **BNG signet's difficulty is unreachable by
       CTAM**. Measured on this machine at `context_size` 27: **~500 hashes per
       second**.

       | target | expected attempts | time at 500/s |
       |---|---|---|
       | regtest `0x207fffff` | 2 | instant |
       | signet powLimit `0x00000377ae…` | ~5.1 M | ~2.8 hours |
       | the test's `--nbits=1d00ffff` (DIFF_1) | ~4.3 G | **~100 days** |

       So no amount of test-side work makes this pass. Either BNG signet gets a
       CTAM-feasible `powLimit` (a GIP-0008 / chainparams consensus decision) or
       the test mines at a difficulty signet consensus would reject. Deliberately
       left failing rather than papered over.

       Two real fixes did come out of it, both kept:
       - `grind` now **polls** a mining job instead of one blocking
         `MineCSHA256` call. A search is unbounded in time while an HTTP request
         must not be, so the blocking form reported a still-running search as
         `Could not connect … (timeout reached)` at 30 s. Verified: a 57-second
         grind now completes and returns a solved header.
       - `tool_signet_miner` captures the miner subprocess's output and logs it
         on failure. It previously discarded it, which is why this took three
         runs to see at all.
2. [ ] tool_utils — bare `AssertionError`; `bitcoin-tx` json output mismatch against `test/util/data` fixtures
3. [ ] rpc_createmultisig — bare `AssertionError`
4. [ ] wallet_anchor — `not(False == True)`
5. [ ] wallet_labels — `not(False == True)`
6. [ ] p2p_blockfilters — `Block sync timed out after 60s`
7. [ ] wallet_groups — `Block sync timed out after 60s`
8. [ ] p2p_headers_sync_with_minchainwork — bare `AssertionError`
9. [ ] feature_csv_activation — `Predicate ''''`
10. [ ] p2p_v2_encrypted — `Predicate ''''`
11. [ ] interface_rpc — batch JSON-RPC response shape mismatch
12. [ ] rpc_scanblocks — `not(474612 == 490274)`
13. [ ] rpc_getblockstats — `Target block height 101 after current tip 0 (-8)`
14. [ ] feature_config_args — still CTAM-connect-refused: the test overwrites `bitcoin.conf` via `util.write_config()`, wiping the injected `ctamresturl`. Needs a test-specific re-provision.

---

## Unknown — never reported (53)

The run died before these produced a result. **Do not assume they pass.**

Killed in flight (21): feature_init, feature_loadblock, feature_reindex_init,
feature_signet, feature_versionbits_warning, mempool_package_rbf, mining_basic,
mining_mainnet, p2p_ibd_stalling, p2p_mutated_blocks, p2p_unrequested_blocks,
p2p_v2_encrypted, rpc_deriveaddresses, rpc_dumptxoutset, rpc_generate,
rpc_getblockstats, rpc_scanblocks, rpc_scantxoutset, wallet_assumeutxo,
wallet_create_tx, wallet_importdescriptors.

(Those 21 left a datadir, so their symptoms *are* recorded above — that is where
the group entries for them come from. The remaining 32 never started and have
no evidence at all.)

---

# Fixed this session (2026-07-29)

Legacy SHA256d proof-of-work removed wherever it stood in for BNG's CTA-SHA256
(GIP-0001…GIP-0004). GIP-0003's invariant — *identity hashes are never compared
with the PoW target* — now holds across the functional layer and the tools.

| # | Change | Status |
|---|---|---|
| 1 | [p2p_invalid_messages.py](test/functional/p2p_invalid_messages.py) — ground SHA256d for a leading `0`/`f` nibble to fake valid/invalid work. Now CTAM-solves the valid header and invalidates via an unrepresentable compact target, the only claim the stateless prefilter can still refute | **PASSED** |
| 2 | `bitcoin-util grind` ([src/bitcoin-util.cpp](src/bitcoin-util.cpp)) — searched `UintToArith256(header.GetHash()) <= target`. Now mines through the CTAM daemon via `MineCSHA256`, behind a new `-ctamresturl` | **builds, links, runs**; errors cleanly against a dead endpoint |
| 3 | [messages.py](test/functional/test_framework/messages.py) `CBlock.is_valid()` — compared `hash_int > uint256_from_compact(nBits)`. Now structural validity only | not exercised |
| 4 | [mining_template_verification.py](test/functional/mining_template_verification.py) `pow_test` — ground SHA256d to miss the target; now `invalidate_ctam_work()` | **PASSED** |
| 5 | [mining_template_verification.py](test/functional/mining_template_verification.py) `nbits_test` + `current_tip_test` — `expect_submit="high-hash"` dropped; the fabricated-parent block is no longer solved | **PASSED** |
| 6 | [interface_http.py](test/functional/interface_http.py) — `high-hash` → `bad-major-work-ctx-size` | **PASSED** |
| 7 | [interface_zmq.py](test/functional/interface_zmq.py) — hashed `hex[:80]`; BNG headers are `BLOCK_HEADER_SIZE` (115) bytes | UNVERIFIED (skipped: no ZMQ in this build) |
| 8 | [contrib/signet/miner](contrib/signet/miner) — `--grind-cmd` now required; `block.solve()` cannot work standalone (it needs the in-test CTAM solver) | UNVERIFIED |
| 9 | Build: `crypto/ctam_client.cpp` + `crypto/ctam_mining.cpp` moved from `bitcoin_node` into a new `bitcoin_ctam` static lib so `bitcoin-util` can link them without dragging in the node or giving `bitcoin-tx`/`bitcoin-wallet` libevent | configures + builds |

## Known, not fixed: solver retains every branch

`solve()` keeps a branch per solved block (`keep_branch=True`);
[`_forget_url_branches()`](test/functional/test_framework/ctam_block_solver.py#L83)
drops the local dict entry and never sends `DELETE /branches/{key}`, while
`_materialize_parent` does delete its intermediates. feature_block reached 1173
distinct branch keys and its daemon then died.

Deliberately **not** patched: nothing ties the retention to an observed failure
(no OOM record survives, and the daemon does not appear to log deletes at all),
and adding `DELETE`s to a component every test depends on could manufacture
404s of exactly the kind in group 2. Fix it once group 2 is understood.

## Still legacy SHA256d: the C++ unit tests

Out of scope for `functional-python-tests`, and GIP-0003's test-migration
section splits them into categories needing different treatment:

- [src/test/util/mining.cpp:65](src/test/util/mining.cpp#L65) — the real one; the shared mining helper
- [src/test/blockencodings_tests.cpp:54](src/test/blockencodings_tests.cpp#L54), `:285` — compact blocks, category 1 (may keep `GetHash()`, but stop calling it proof)
- [src/test/headers_sync_chainwork_tests.cpp:31](src/test/headers_sync_chainwork_tests.cpp#L31) — category 3, needs real CTA-SHA256 work
- [src/test/fuzz/p2p_headers_presync.cpp:148](src/test/fuzz/p2p_headers_presync.cpp#L148)

`src/test/pow_tests.cpp` is category 4 and legitimately stays as it is: it
feeds synthetic `uint256` values to `CheckProofOfWork()` and tests only compact
target arithmetic.
