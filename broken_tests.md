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

## Group 1 — bech32 HRP: `bcrt1` vs `bngr1` (10 tests) — DONE

BNG regtest's HRP is `bngr`, but the framework and its fixtures still carried
Core's `bcrt1`. Test-side only; no node change. Every literal was converted by
decoding it and re-encoding under `REGTEST_BECH32_HRP`, so the payloads are
untouched and only the HRP and checksum differ. The converter reproduced, from
Core's addresses alone, exactly the `bngr` strings the failures had reported —
which is what makes this a mechanical change rather than a guess.

1. [x] rpc_decodescript
2. [x] rpc_deriveaddresses (both parameterizations)
3. [x] rpc_invalid_address_message
4. [x] wallet_hd
5. [x] wallet_importdescriptors
6. [x] wallet_labels
7. [x] wallet_signer
8. [x] wallet_taproot
9. [x] interface_rpc
10. [x] rpc_generate — bech32 part fixed; now fails elsewhere, see group 3a

Structural changes worth knowing:

- `REGTEST_BECH32_HRP` moved from `address.py` down into
  [segwit_addr.py](test/functional/test_framework/segwit_addr.py), the lowest
  bech32 module, and is re-exported from `address.py`. `script_util.py` needs
  it but `address.py` imports `script_util`, so the constant had to live below
  both.
- `ANCHOR_ADDRESS` in [script_util.py](test/functional/test_framework/script_util.py)
  is now derived from the HRP rather than written out.
- [wallet_taproot.py](test/functional/wallet_taproot.py) hardcoded `"bcrt"` in
  a call to `encode_segwit_address`.
- The JSON fixtures `data/rpc_decodescript.json` and `data/rpc_psbt.json` also
  held addresses. Changing an address inside `addr(...)` invalidates the
  descriptor's `#checksum`, so those were recomputed with `descsum_create`.

**`rpc_invalid_address_message` needed care and did not just get a substitution.**
Its constants split three ways: 8 have valid checksums and are invalid only by
segwit rules (re-encoded, defect preserved); 4 are *deliberately corrupted* at
fixed character positions and assert exact `error_locations`. For those, the
valid original was recovered by brute-forcing the corrupt positions, converted
to `bngr`, then re-corrupted at the same indices — `bcrt` and `bngr` are both
4 characters, so the asserted locations still hold. `BECH32_INVALID_PREFIX`
stays `bc1…` on purpose: it tests a foreign HRP.

### Not actually this group

- [x] **rpc_validateaddress** — **passes**. Its vectors were *mainnet* BIP-173
      reference addresses (`bc1…`), and BNG's mainnet HRP is `bng` (`tbng` for
      testnet, `bngr` for regtest —
      [chainparams.cpp:216](src/kernel/chainparams.cpp#L216)), so every vector
      was a foreign HRP and collapsed to the generic "Invalid or unsupported
      Segwit (Bech32) or Base58 encoding."

      Decision taken: the `bc1` vectors are re-encoded under `bng`, keeping the
      witness version and program byte for byte, recomputing the checksum with
      the same variant (bech32 vs bech32m) the reference vector used, and
      reproducing each vector's deliberate defect exactly (corrupt checksum,
      mixed case, out-of-charset character, oversized program, bad padding, …).
      Every re-encoded vector was verified to yield the *same* validateaddress
      error string as the reference vector it came from; only the
      `error_locations` offsets shift, because `bng` is one character longer
      than `bc`. The `tc1`/`tb1` vectors are kept verbatim — their defect *is*
      the HRP, and they are still foreign on BNG.

      To answer the "no longer checks the published vectors" objection, the
      untouched BIP-173/350 vectors are kept in a new `BITCOIN_MAINNET_DATA`
      list, asserting the one thing they can still assert on BNG: a Bitcoin
      mainnet address is never valid here. The rationale is written into the
      test's module docstring.

- [x] **rpc_psbt** — **passes**. Cause was as diagnosed: BNG mixes
      `BNG_REPLAY_PROTECTION_FORKID = 0x00474E42` into the sighash
      ([interperter.h:41](src/script/interpreter.h#L41), GIP-0002), so every
      signature in a Core-derived fixture is wrong here. Regenerated on a BNG
      regtest chain, by exact string replacement so the file's formatting and
      all unrelated vectors stay byte-identical (9 lines changed):

      - `signer[0].result`, `signer[1].result` — re-signed. `signer[2..5]`
        needed no change (those vectors do not produce signatures).
      - `combiner[0]` — its `combine` inputs *are* the two signer results, so
        the substitution carries, and its `result` was recomputed.
        `combiner[1]` verified unchanged — combining is a pure merge, so the
        note's claim that the combiner vectors were broken was wrong.
      - `finalizer[0]` / `extractor[0]` — these *were* broken, which the note
        missed: finalization has to assemble a scriptSig from signatures that
        verify, and Core's do not. Rebuilt from the regenerated signatures, so
        the BIP-174 sign → combine → finalize → extract chain stays intact.
        Note the finalizer input now equals the combiner output; they differed
        before only because the published vector came from a different signer,
        and Core's deterministic (RFC6979) nonces make them identical here.
      - `creator[0]` verified unchanged (pure tx construction).

      One hardcoded literal in `rpc_psbt.py` itself had the same problem: the
      signed-but-not-finalized PSBT at the `analyzepsbt` "Finalizer as next"
      check reported `updater`, because its Core signature does not verify.
      Replaced with an equivalent PSBT minted on a BNG chain (one signed,
      unfinalized P2WPKH input, two outputs).

---

## Group 1a — Bitcoin Core's regtest genesis hash, hardcoded (4 tests) — DONE

Found while working group 1. Core's regtest genesis
`0f9188f13cb7b2c71f2a335e3a4fc328bf5beb436012afca590b1a11466e2206` was written
into four tests; BNG's is
`fa25ba7dcf8eabb73aea26187ec7747d75ce9a6ccf33f70b188a752549f09312` (confirmed
three ways: node `debug.log` at "Initializing chainstate", consistency across
separate test datadirs, and it is exactly what `interface_rpc` received).

1. [x] interface_rpc — **passes**
2. [x] wallet_importdescriptors — **passes**
3. [x] rpc_getblockstats — **passes**, see below
4. [ ] p2p_headers_sync_with_minchainwork — genesis fixed, now `getbestblockhash` > 120 s (group 3)

- [x] **rpc_getblockstats** — **passes**. The deeper problem was
      `data/rpc_getblockstats.json`: a fixture of pre-mined *blocks* generated
      under Core's rules. `submitblock` rejected them on BNG (BNG's header
      carries GIP-0003's extra field, so they do not even parse), the tip never
      left 0, and every later assertion failed with `Target block height 101
      after current tip 0 (-8)`. Regenerated on a BNG regtest chain.

      Two constants in the test had to follow the new tip block:
      `utxo_size_inc` 441 → 435 and `utxo_size_inc_actual` 300 → 294.
      `utxo_increase` (6), `utxo_increase_actual` (4) and every genesis
      assertion were verified unchanged, and block 102's stats came out
      identical to Core's fixture in every field except hash and time.

      Three things the stock `--gen-test-data` mode cannot do any more, worked
      around in a throwaway driver rather than by editing the test:

      1. It calls `createwallet` but the test never marks itself as using a
         wallet, so the node comes up with `-disablewallet` and the RPC is
         missing. The driver reuses the framework's own deterministic-coinbase
         wallet instead.
      2. Its `mocktime` (1525107225, 2018-04-30) predates BNG's regtest genesis
         (1598880000, 2020-08-31), so every mined block came out
         `time-too-new`. The fixture now uses 1769169600 — BNG's mainnet
         genesis timestamp.
      3. It calls `settxfee`, which this Core baseline has deprecated behind
         `-deprecatedrpc=settxfee`.

      **Left for a decision:** regenerating with the current wallet defaults
      makes change follow the *recipient's* address type, so with these legacy
      sends nothing is segwit and the fixture's `swtxs` / `swtotal_size` /
      `swtotal_weight` all go to 0 — silently dropping that coverage. The
      fixture was therefore generated with `-changetype=bech32`, which restores
      it (`swtxs` 2, vs 4 in Core's, the remainder being coin-selection drift).
      That flag lives only in the throwaway driver, so a future
      `--gen-test-data` run will *not* reproduce this fixture.

---

## Group 1b — Core-derived signatures and pre-mined blocks — SWEPT

The sweep this section used to ask for, now done. Every functional test carrying
a long hex/base64 literal was checked, and the result splits cleanly in two.

**Signatures — clean.** Only `rpc_psbt` was ever affected, and it is fixed
above. Three other candidates carry Core-signed transactions but **pass**,
because nothing in them ever verifies a signature — the literals are only
decoded or echoed back:

| test | literals | why it is fine |
|---|---|---|
| `rpc_decodescript` | signatures, imposter pushes, 4 raw txs | `decodescript`/`decoderawtransaction` parse only |
| `rpc_rawtransaction` | 2 raw txs, a coinbase | decode-only |
| `wallet_signrawtransactionwithwallet` | BIP-143 raw tx, a witness stack | the witness is echoed in an `errors` field, never verified |

These are worth leaving alone: script *parsing* is inherited from Core
unchanged, so the published vectors still test something real, and re-signing
them would trade external vectors for a snapshot of ourselves.

**Pre-mined blocks — two latent failures, neither running today.** BNG's header
carries GIP-0003's `nMajorWorkCtxSize`/`nMinorWorkRounds`, so Core block hex
does not even deserialize here (`from_hex(CBlock(), ...)` yields `ntx = 0`,
exactly as with `rpc_getblockstats.json` before it was regenerated):

- [ ] **feature_signet** — `signet_blocks` is 10 pre-mined Core signet blocks.
      Confirmed unparseable as BNG blocks, so `submitblock` would reject them.
      Currently *masked*: the test dies earlier at
      [feature_signet.py:90](test/functional/feature_signet.py#L90) with
      `'generatetoaddress' RPC took longer than 30 seconds`, which is a CTAM
      mining timeout (group 3), not a fixture problem. Regenerating this fixture
      also needs a signet challenge signer, so it is a separate job — and it
      cannot be verified until the mining timeout is fixed.
- [ ] **tool_bitcoin_chainstate** — `block_one` is Bitcoin *mainnet* block 1
      (prev hash is Bitcoin's genesis). Same parse failure. Currently *masked*:
      the test skips entirely via `skip_if_no_bitcoin_chainstate()` because the
      `bitcoin-chainstate` binary is not built here, so this cannot be verified
      either.

---

## Group 1c — replay protection was never asserted (new test)

Found while doing the sweep, and arguably the reason the Core-signed fixtures
survived so long: **nothing tested that a Core signature fails on BNG.**
`src/test/bng/replay_protection_tests.cpp` covers only the positive direction —
that signatures committing to `BNG_REPLAY_PROTECTION_FORKID` verify.

- [x] **feature_bng_replay_protection** — new, **passes**. Asserts the negative
      direction, which is the property replay protection actually rests on:

      1. Legacy P2PKH and SegWit v0 P2WPKH spends signed with Core's preimage
         (the framework's existing `sign_input_legacy_old` /
         `sign_input_segwitv0_old`) are rejected by the mempool with
         `script-verify-flag-failed`, while the *same* transaction signed with
         BNG's preimage is accepted and relayed. Testing both directions means
         the test cannot pass by rejecting everything.
      2. A genuine Core artifact — the fully-signed BIP-174 PSBT that
         `data/rpc_psbt.json` carried until it was regenerated — still decodes
         (GIP-0002 changes the sighash, not the encoding) but cannot be
         finalized, and `analyzepsbt` does not report `finalizer`.

      Verified non-vacuous by mutation: substituting a BNG signature for the
      Core one makes the tx accepted (`allowed=True`) and the test fail.

---

## Group 3a — one CTAM mining job at a time (1 test, new)

- [ ] **rpc_generate** — `BNG attempted to start a second CTAM mining job (-32603)`.
      Surfaced only after the bech32 fix let the test get this far. A node-side
      concurrency problem, not a test one: two mining requests overlap where the
      backend allows only one. Related in spirit to group 3's RPC hangs.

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

An RPC exceeds the 30 s timeout (`HTTP_TIMEOUT` in
[authproxy.py:47](test/functional/test_framework/authproxy.py#L47)). Always a
call that waits on chain state while CTAM work is in progress.

**No root cause established yet. Read
[`trunk-write-discipline.md`](doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/trunk-write-discipline.md)
before theorising — an earlier revision of this section asserted a lock-contention
cause that was both unmeasured and already documented there.**

*Mining does not hold a lock across its round-trip.*
`CtamMiningBackend::SolveHeader` ([ctam_miner.cpp:243](src/node/ctam_miner.cpp#L243))
takes `cs_main` only to read the tip ([:386-394](src/node/ctam_miner.cpp#L386))
and the trunk mutex only around the status check
([:255-261](src/node/ctam_miner.cpp#L255)). The job-polling loop holds neither.

*Verification does not hold the trunk lock either, by design and in the code.*
GIP-0003's Corollary B — *"throwaway work needs no lock"* — says branch work
needs optimistic concurrency (the `expect_height`/`expect_block_hash`
precondition plus a rebuild on `409 tip-mismatch`), not mutual exclusion,
because a branch never mutates the trunk. `VerifyHeaderOnce`
([ctam_miner.cpp:434](src/node/ctam_miner.cpp#L434)) states and honours this:
branch-based, never commits, never resizes, no `GetCtamTrunkMutex()`.

The `trunk-write-discipline.md` work items are further along than that document
claims: **W1** (no trunk writes in verification), **W2** (branch-based verify,
retained lineages + `clone_from`), and **W3** (node-scoped client —
`chainman.GetCtamMiningBackend()` at [validation.cpp:118](src/validation.cpp#L118),
not a `CtamMiningBackend` per call) have all landed, and the typed
`VALID / INVALID_HEADER / BRANCH_STATE_MISMATCH / TRUNK_MOVED / BACKEND_UNAVAILABLE`
taxonomy plus `IsTimeout()` handling covers much of **W4**. The doc's §3
deletion table and §6 ordering note are stale and should be trued up (`W10`).

What genuinely remains is the one cost that document already books as **W4** and
declines to call a bug: `ContextualCheckBlockHeader` is
`EXCLUSIVE_LOCKS_REQUIRED(::cs_main)`, the digest cannot be computed in-process,
so a synchronous round-trip inside the `cs_main` window survives. W4's open
question — *"whether the check can be hoisted out of the lock-held path at all"* —
is the design decision, and it is recorded there, not here.

**What to do first is measure, not patch.** The one piece of evidence in hand
points away from a lock: `rpc_rawtransaction` (item 5) is listed here as
`generatetoaddress > 30 s` yet **passed twice** in small batches this session,
and the run that produced this list OOM-ed a 24 GB machine at 4 jobs. So re-run
the group at `--jobs 1` and see what survives before attributing anything to
contention.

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
3. [ ] mining_mainnet — `not(bad-diffbits == None)`. **Needs redesign, and then
       hits the same wall as `tool_signet_miner`.** Not a fixture-format problem:
       `data/mainnet_alt.json` holds only `timestamps` and `nonces` arrays (2016
       each) and the test builds BNG `CBlock`s itself, so the blocks deserialize
       fine. Three separate mismatches, in increasing order of severity:

       1. **It starts at Bitcoin's difficulty.**
          [mining_mainnet.py:62](test/functional/mining_mainnet.py#L62) sets
          `nBits = DIFF_1_N_BITS` (`0x1d00ffff`) for every block below 2016. BNG
          mainnet's `powLimit` is `0000ffff…` = `0x1f00ffff`
          ([chainparams.cpp:152](src/kernel/chainparams.cpp#L152)), and its
          genesis is mined at that value
          ([:197](src/kernel/chainparams.cpp#L197)). With no retarget before
          2016, the expected `nBits` at height 1 is `0x1f00ffff`, so the very
          first `submitblock` returns `bad-diffbits` — which is the reported
          failure, at height 1, not at the retarget boundary.
       2. **Its retarget narrative is Bitcoin's, not GIP-0003's.** The test's
          point is DIFF_1 → DIFF_4 at height 2016 (`next.bits`, `next.difficulty`
          at [:103-106](test/functional/mining_mainnet.py#L103)). Under GIP-0003
          retargets *alternate* between the energy field and
          `nMajorWorkCtxSize` on a schedule derived from parent median time past,
          so at a boundary that falls in a memory week `nBits` carries forward
          and the adjustment lands on the other field entirely. The assertion
          would then be checking the wrong field, not merely the wrong number.
       3. **The nonces are SHA256d artifacts.** All 2016 were ground against
          Core's PoW. BNG has no SHA256d work check, but it does have a CTAM one
          (`CheckCtamProofOfWork` under `fCheckPOW`), and these nonces do not
          satisfy it — so every block fails even once 1 and 2 are fixed. The
          chain would have to be re-ground through CTAM.

       And that is where it becomes a decision rather than work. Re-grinding
       2016 blocks at `0x1f00ffff`, using the ~500 hashes/s measured for
       `tool_signet_miner` in group 9:

       | target | ratio vs regtest | expected attempts | time at 500/s |
       |---|---|---|---|
       | regtest `0x207fffff` | 1 | 2 | instant |
       | BNG mainnet `0x1f00ffff` | ~32768× harder | ~65 k | ~130 s **per block** |
       | × 2016 blocks | | | **~73 hours** |

       (Arithmetic from the compact-target ratio
       `(0x7fffff·2^232)/(0xffff·2^224) ≈ 32768`, against group 9's measured
       rate — not re-measured here.) So `mining_mainnet` belongs with
       `tool_signet_miner`: it cannot pass as written on any machine, and the
       real question is whether BNG wants a CTAM-feasible mainnet difficulty for
       tests (a `-ctamtestdiffbits`-style override already exists at
       [validation.cpp:98](src/validation.cpp#L98)) or whether this test should
       assert the GIP-0003 retarget schedule directly from
       `GetNextWorkRequired`/`GetNextCtamMajor` without replaying 2016 blocks.
       The latter is almost certainly the right shape and would test more than
       the original did.
4. [~] mining_basic — `TestBlockValidity failed: time-too-new` (block timestamp)
5. [~] rpc_blockchain --v1transport / --v2transport — same `time-too-new`
6. [~] wallet_create_tx — same `time-too-new`

**Cause found; fix applied but UNVERIFIED** (the test runner could not be
invoked at the end of this session — tooling outage, not a test failure). Re-run
`./run-all-tests.sh --jobs 1 wallet_create_tx.py mining_basic.py rpc_blockchain.py`
to confirm before ticking these.

The old diagnosis above — `create_block()` defaulting `nTime` to
`time.time() + 600` — was **wrong**. That default is only reached when neither
`ntime` nor a template `curtime` is given, and +10 min against a node running at
real time is well inside the 2 h window.

The actual cause is a single framework constant:

```
# test/functional/test_framework/blocktools.py
TIME_GENESIS_BLOCK = 1296688602   # <- Bitcoin's regtest genesis (2011-02-02)
```

BNG's regtest genesis is **1598880000** (2020-08-31,
[chainparams.cpp:640](src/kernel/chainparams.cpp#L640)). All three tests do
`setmocktime(TIME_GENESIS_BLOCK)` and then mine — `wallet_create_tx.py:30`,
`mining_basic.py:72`, `rpc_blockchain.py:110`. With Core's value the node's
clock sits ~9 years *before* its own genesis, while a new block's timestamp
still has to exceed the genesis median-time-past, so every block is
`time-too-new`. Changed to BNG's value.

This is the same failure this session already hit and *empirically confirmed*
in `rpc_getblockstats`: its fixture mocktime of 1525107225 (2018) produced
exactly `time-too-new`, and moving it past the regtest genesis fixed it.
1296688602 is earlier still, so the mechanism is established even though these
three tests have not yet been re-run.

Reach is wider than this group: `TIME_GENESIS_BLOCK` is also used by
`wallet_listdescriptors.py` as the expected descriptor `timestamp` (a wallet
born on a fresh chain is stamped with the genesis time, so those six assertions
were wrong too) and by `feature_cltv.py:64` as a past locktime (still past
under the new value, so unaffected).

---

## Group 7 — reindex and restart (4 tests)

1. [ ] feature_reindex — `not(0 == 3)`
2. [ ] feature_reindex_init — `not(0 == 200)`
3. [ ] wallet_reindex — `not(0 == 50)`
4. [ ] feature_init — `bitcoind should have exited within 60s with expected error Corrupted block database detected.`

All four are "chain height is 0 after a restart that should have rebuilt it" —
CTAM trunk reconciliation on reindex.

### Startup ordering on `-reindex` (verified by reading `init.cpp`)

`ctam_sync.{h,cpp}` contain **zero** references to reindex — CTAM sync has no
reindex awareness at all. The init sequence is:

| [`init.cpp`](src/init.cpp) | what happens |
|---|---|
| [:1933](src/init.cpp#L1933) | `initload` thread starts `ImportBlocks(...)` — **asynchronous**. On reindex this is what rebuilds the index and calls `ActivateBestChain()` to reconnect every block. |
| [:1969-1974](src/init.cpp#L1969) | init waits for **the genesis block only** (`TipBlock()` non-null). The comment at [:1958-1968](src/init.cpp#L1958) states that on reindex / reindex-chainstate the tip is connected by `ActivateBestChain()` on that thread. |
| [:1987](src/init.cpp#L1987) | `chain_active_height` is read from whatever is connected at that instant. |
| [:2012](src/init.cpp#L2012) | `node.ctam_sync->EnsureAlignedTo(chainman, ActiveTip())` — **aligns the CTAM trunk to that possibly-partial tip**. |
| [:2018](src/init.cpp#L2018) | `RegisterValidationInterface(node.ctam_notifications.get())` — **after** `ImportBlocks` has been running for a while. |

The comment at [:2002-2007](src/init.cpp#L2002) justifies this placement as
"after chainstate load, before `connman->Start()`". That premise holds on a
normal start and is **false exactly on reindex**, where chainstate load is still
in flight on the initload thread. So the failing group is the one case the
placement did not account for.

Two distinct consequences, both from the ordering above:

- **A. Alignment races the import.** `EnsureAlignedTo` can snapshot a chain that
  is still being rebuilt — plausibly height 0 — and align the trunk to that.
- **B. Connect notifications are dropped.** Every `BlockConnected` fired by
  `ImportBlocks` before `:2018` reaches no subscriber, so the trunk never learns
  about those blocks. This is not reindex-specific: it applies to `-loadblock`
  too (`feature_loadblock` is in the never-reported list).

**This race also exists in Core, but is benign there.** Core has no trunk to
keep aligned, so a partially-connected chain at the moment of the height capture
costs nothing, and by the time the test's `getblockcount()` RPC lands
`ImportBlocks` has finished. BNG made the same race consequential by hanging
trunk alignment and a notification subscription off it.

**Still a hypothesis for the failures themselves.** The ordering is verified; that
it *produces* these four results is not. Confirm from a failing node's
`debug.log`: look for alignment to a low height followed by `ctam-state-mismatch`
/ `ctam-unavailable` on subsequent connects, or a trunk that never advances. For
item 4 specifically, check whether the `InitError` at
[:2014](src/init.cpp#L2014) (`Failed to align CTAM trunk state to the active
chain: …`) is firing *instead of* the `Corrupted block database detected` message
the test waits for — that would explain the wrong-error timeout directly.

Fix shape (node-side, not attempted here — it is an init-ordering change on a
path that cannot be validated without running the suite): register
`CtamChainNotifications` **before** the initload thread starts, so no connect
event is lost, and move trunk alignment to after import completes (or make it
idempotent and re-run it when the import finishes). Both belong with `W8`
("repair, not prevention") in
[`open-work-items-post-reorg.md`](doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/open-work-items-post-reorg.md).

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
5. [x] wallet_labels — **passes** (bech32, group 1)
6. [ ] p2p_blockfilters — `Block sync timed out after 60s`
7. [ ] wallet_groups — `Block sync timed out after 60s`
8. [x] p2p_headers_sync_with_minchainwork — moved: Core genesis hash (group 1a), now an RPC hang (group 3)
9. [ ] feature_csv_activation — `Predicate ''''`
10. [ ] p2p_v2_encrypted — `Predicate ''''`
11. [x] interface_rpc — **passes** (Core genesis hash, group 1a)
12. [ ] rpc_scanblocks — `not(474612 == 490274)`
13. [ ] rpc_getblockstats — moved to group 1a: Core-mined block fixture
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
