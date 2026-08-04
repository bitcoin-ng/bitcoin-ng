# Broken tests

## C++ unit tests (`./run-all-tests.sh cpp-unit-tests`)

**None known.** 158/158 pass after the `GetPowHash()` contract landed
(`doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/GetPowHash-contract.md`), as of 2026-08-03.

### Timing: 966s (16 min) for the whole suite, sequential

`ctest` runs suites one at a time and shares a single CTAM daemon, so wall time is the sum. Every
block in a `TestingSetup`-derived fixture is now mined through CTAM, and that dominates: a suite's
cost tracks how many blocks it mines and how often it re-aligns CTAM, not how much C++ it runs.

**125 of 158 suites finish in under one second**, 14 more in under ten. Nineteen account for
essentially all of the 966s:

| Suite | Time | Why |
|---|---|---|
| `bench_sanity_check` | 254s | runs every benchmark once |
| `validation_chainstatemanager_tests` | 102s | snapshot/background-chainstate work over two chainstates |
| `validation_block_tests` | 93s | randomised 50+ block tree with forks, then 10 threads racing to submit it |
| `txpackage_tests` | 75s | |
| `wallet_tests` | 60s | |
| `interfaces_tests` | 49s | |
| `miniminer_tests` | 40s | |
| `secp256k1_tests` | 26s | not ours; unchanged from Core |
| `blockfilter_index_tests` | 26s | two 10-block forks and a reorg between them |
| `rbf_tests` | 24s | |
| `txdownload_tests`, `spend_tests`, `txvalidationcache_tests`, `coinstatsindex_tests`, `blockmanager_tests`, `blockchain_tests` | 16-18s | |
| `secp256k1_noverify_tests`, `coinselector_tests`, `miner_tests` | 11-12s | |

Two are worth watching because their cost is CTAM round trips, not computation:
`validation_block_tests` re-aligns CTAM to an arbitrary branch point before every single block it
mines (`EnsureCtamAlignedTo`), and `blockfilter_index_tests` resets and replays the whole 100-block
chain twice. Both were cheap before block ids became digests. If either grows, the fix is fewer
replays, not a longer timeout.

The CTAM daemon these run against is a **debug** build (`ctam/target/debug/ctam`) — the log shows
~68 mining attempts/second. A release build would move most of the numbers above.

### Note on running the suite

**Run it under `caffeinate -dimsu`.** The suite is long enough that an idle Mac will sleep in the
middle of it, and in `ctest` output that is indistinguishable from a hung suite: three suites came
back `***Timeout` at 913s, 992s and 964s, and `pmset -g log` showed sleeps of 913s, 941s and 956s
starting at the same seconds. The CTAM daemon log confirms it from the other side — mining job 99
reported `elapsed_ms=574` across 955 seconds of wall clock, because a suspended process's monotonic
clock does not advance. All three passed in 66s, 64s and 39s on a re-run with sleep inhibited.
Before believing a timeout, check `pmset -g log | grep Sleep`.

`ctest` shares **one** CTAM daemon across every suite in a run (`run-all-tests.sh` starts it).
Running two `ctest` invocations concurrently, or reusing a daemon whose trunk was left somewhere
by a previous run, produces a large, convincing and entirely spurious failure list —
`mining job not found`, `a mining job is already running`, `branch-not-found`,
`persistence is out of sync`, `context_size N does not match expected`. If you see those, the
daemon is contended or dirty; restart it and re-run before believing anything.

Run with `--timeout N`. Two of the failures below presented as a hang rather than an error.

---

## What the `GetPowHash()` contract broke, and the patterns behind it

Six suites failed and one hung when the contract landed. Recorded because each is a *pattern* that
will recur, not because the individual tests were interesting.

### 1. Between mining a block and connecting it, CTAM's trunk is ahead of BNG's tip

**The big one.** Solving a block commits its winning branch to CTAM's trunk, so the trunk sits at
height H while the block is not connected yet and `ActiveChain().Tip()` is still H-1. Hand
validation the bare block or header in that window and it fails with
`ctam-state-mismatch: CTAM has no retained verification lineage for the requested header parent`,
or you get a `BOOST_REQUIRE` on a header that never got indexed.

**This is not CTAM refusing to rebuild the state.** The parent is one commit behind the trunk, far
inside `rewind_usable_depth`, and `GetPowHashOnce()` has a rewind path for exactly this shape. It
does not fire: every rewind target in that function is derived from `observed_trunk_index`, which
is `active_tip->GetAncestor(status.bng_height)` — and the trunk names a block **above** the active
tip that BNG has not indexed yet, so it resolves to `nullptr` and each candidate target with it.
The one case that rewinds without an index entry, `direct_historical_parent`, additionally requires
`expected_parent_index == nullptr`, which is false here because the parent is the tip. The result
is `VerificationStateError` → `BRANCH_STATE_MISMATCH`, i.e. *cannot tell*, fail-closed and no peer
punished. It is a gap in anchor resolution, not a cost or a limit. See "Open questions" below.

For our own mined blocks the round trip is avoidable anyway — the miner already holds the digest,
and this is what `ProcessNewBlock`'s `known_pow_hash` was for. It must hand it over:

- `SolveHeader()` takes a `uint256* pow_hash` out-param. Use it.
- Full blocks: `ProcessNewBlock(..., &pow_hash)` / `AcceptBlock(..., &pow_hash)` — the
  `known_pow_hash` parameter was already there.
- Bare headers: `ProcessNewHashedHeaders(std::span<const HashedHeader>, ...)`, added for this.
  `ProcessNewBlockHeaders(std::span<const CBlockHeader>, ...)` is for headers off the wire, whose
  ids we *do* derive, and it has no way to accept one.

Fixed in `test/util/setup_common.cpp` (`TestChain100Setup::CreateBlock`/`CreateAndProcessBlock` —
this one alone aborted ~20 suites), `coinstatsindex_tests.cpp`, `validation_block_tests.cpp`,
`blockfilter_index_tests.cpp`. `test/util/mining.cpp` already did it right and is the reference.

Once a header is indexed this way, a later `ProcessNewBlock` of the same block needs no hash: the
duplicate check is keyed on the local preimage id and short-circuits before any CTAM call.

### 2. Checks that re-derived an id are gone; their replacements are elsewhere

`BlockManager::ReadBlock()` used to re-hash what it read and refuse a block whose id disagreed
with the index. It cannot: the bytes are not enough. The index is trusted the way `blk*.dat`
already was, and self-consistency is checked once at load, in `BlockTreeDB::LoadBlockIndexGuts()`
(stored id vs. leveldb key, genesis/parent shape, genesis id vs. `hashGenesisBlock` — contract
§5.2).

A test for the deleted check is not a test to fix in place. `blockmanager_readblock_hash_mismatch`
became `blockindex_stored_id_must_match_db_key`, aimed at where the guarantee actually lives now.

### 3. Predicates that used to say "is this genesis?" by hashing

`CheckSignetBlockSolution()` compared `block.GetHash()` to `hashGenesisBlock`; it now tests
`hashPrevBlock.IsNull()`. Equivalent on a real chain, **not** equivalent for a synthetic
`CBlock{}` — whose `hashPrevBlock` is null, so every solution was reported valid.
`validation_tests/signet_parse_tests` gives its block a parent now. Any test building a bare
`CBlock` and expecting non-genesis treatment has this bug.

### 4. Legacy Bitcoin Core test vectors (80-byte header)

Core's data carries 80-byte headers, which BNG cannot parse. `BngBlockVectorFromLegacyHex()`
splices the BNG-only fields into a legacy hex block; `BngBlockVectorFromLegacyBytes()` does the
same for raw bytes (`test/util/setup_common.cpp`).

`bench/data/block413567.raw` is one of these, and nothing had converted it. Fixed in
`bench/checkblock.cpp`, `bench/load_external.cpp`, `bench/readwriteblock.cpp` and
`bench/rpc_blockchain.cpp`; `bench/strencodings.cpp` uses the file as an opaque blob and needs
nothing.

Two things made this cost more passes than it should have. `bench_sanity_check` runs every
benchmark once and aborts at the **first** failure, so each fix only reveals the next one — at
~2 minutes a pass, find them all at once by grepping for `data::block413567` rather than iterating.
And a synthetic `CBlock{}` has zeroes in the BNG-only header fields, which `CheckBlockHeader`
rejects (`bad-major-work-ctx-size`) before it looks at anything the bench is actually measuring;
`bench/duplicate_inputs.cpp` was asserting on the reject *reason* and got the wrong one.

### 5. A CTAM invariant that was never an invariant

`DeriveGenesisPowHash()` treated `branch_key != 0` as "a branch was retained". CTAM reports the key
of the ephemeral branch it hashed on even when `branch_kept` is false, and that counter does not
restart at an `AdminReset` — so *any* suite running after one that reset the daemon failed genesis
derivation (`node_init_tests`, which uses `BasicTestingSetup` and therefore inherits whatever the
previous suite left). `branch_kept` is the whole answer, as it already was at every other call
site and in the mocks.

### 6. A mock that stalls its own event loop cannot make a client time out

`ctam_miner_tests/solve_header_retries_same_job_after_poll_timeout` forced a poll timeout with
`-ctamtimeoutms 1` plus a 1500ms `sleep_for` in the mock's handler. Both halves were wrong:

- The mock pumps libevent from one thread that sleeps 1ms per non-blocking iteration, so even an
  immediate reply takes several ms. A 1ms budget raced the *first* `/status` and killed the call
  before mining started.
- The sleep blocks that same loop, so the client's retries pile up unserved and each one eats
  another queued reply when the loop resumes. How many depends on the timeout, the poll backoff
  and the machine — the client eventually parsed a `/status` body as a mining job.

`MockReply` grew a `drop` flag: record the request, never answer it, stay responsive. Use `drop`
to make a client time out; use `delay` only to measure how long a call takes.

---

## Functional tests (`./run-all-tests.sh functional-python-tests`)

Re-run from 2026-08-04. Per-test state, the fix log and the still-open categories live in
[`functional-suite-tracker.md`](functional-suite-tracker.md); this section keeps only the patterns.

Drop cached chain data and persisted CTAM state directories before believing a run: the header
change invalidated those, and the id change invalidates every block id and the genesis constant on
top of it.

Two patterns from that run that generalise beyond the functional suite:

- **A block's id is not derivable from its bytes, on either side of the wire.** The Python
  framework had to stop computing SHA256d for `CBlockHeader.hash_hex`/`hash_int` and start getting
  the digest from a daemon. Anything else that "hashes a header" is the same bug wearing a
  different hat.
- **Deriving an id for a header whose parent is not the trunk tip costs a rewind, and the rewind
  runway is finite.** Before assuming a CTAM daemon "cannot" answer, check whether the answer is
  already sitting in a node's block index — a BNG header carries its own height, so a header on a
  node's active chain is identified by one `getblockhash` and a byte comparison, no CTAM at all.
  That is the difference between a two-RPC lookup and a 291-step rewind that fails.

### 6b. A procedure that takes the id as an input cannot serve a path where the id is the output

`CtamRestClient::ReplayAndCommitRun` is the fast-forward: one overlay branch advanced across a
run, committed once per ≤16-block segment. Its step struct takes `bng_block_hash` as an **input**,
and every caller has one because it comes off an existing `CBlockIndex`.

`-reindex` and `-loadblock` cannot use it. There the id **is** the digest the step is about to
produce — rebuilding the index *is* re-deriving identity. `bng_height` is available, since a BNG
header carries its own height; the hash is not.

So the two are siblings, not one thing: fast-forward replays headers that are already identified
and does nothing around blocks; a rebuild does the same one-branch advance but each digest becomes
that block's id and feeds `AcceptBlock`. Built as `CtamChainRebuild`; design and the ways it
differs from that design: [`architecture/15-chain-rebuild.md`](../architecture/15-chain-rebuild.md).

The general shape, worth checking anywhere else identity is rebuilt from bytes: **if a routine
takes the block id as a parameter, it presupposes the very thing a rebuild has to compute.** The
same test applies outside the daemon: `contrib/linearize/linearize-data.py` reads an 80-byte header
and takes SHA256d of it as the block id, which is why `feature_loadblock` hangs before it ever
reaches `-loadblock`.

The second-order consequence, which cost more to find than the first: **a rebuild cannot be handed
a run at all.** A block's successor is the record whose `hashPrevBlock` is that block's id, so the
replay order is only knowable one block at a time, as the ids appear. Anything shaped like
"here is the ordered work, call me per step" presupposes the ordering, and the ordering is
downstream of the very computation being ordered. What works is a session the caller drives.

Corollary about test coverage. `ctam_restart_coordination.py` covers every way the trunk can be
wrong relative to a chain that is *already on disk*, and its `assert_fast_forwarded()` measures
`rewind_depth`, which counts commits. It has no case where the chain is rebuilt from bytes. It
passing while every reindex test fails is not a contradiction — it is the two paths being
genuinely different, and it is why a green coordination suite was not evidence that restart worked.

### 7. BNG changed regtest's bech32 HRP, and hard-coded addresses did not follow

Regtest's `bech32_hrp` is `"bngr"`, not Core's `"bcrt"` (`kernel/chainparams.cpp`). Core's
hard-coded regtest addresses therefore do not decode at all on a BNG chain — `DecodeDestination`
returns an invalid destination and the caller trips an assert well away from the cause
(`assert(IsValidDestination(dest))` in `test/util/mining.cpp`, reached from the wallet benches).

`ADDRESS_BCRT1_UNSPENDABLE` (witness v0, 32-byte all-zero program) is now
`ADDRESS_REGTEST_UNSPENDABLE` = `bngr1qqqq…am2lr0`, renamed because a name that spells the wrong
HRP is how this stays hidden. Re-encode rather than invent: `decode_segwit_address('bcrt', old)`
then `encode_segwit_address('bngr', ver, prog)` from
`test/functional/test_framework/segwit_addr.py`.

The same mismatch is why the functional framework's shared chain-cache bootstrap breaks — it
hard-codes `bcrt1` too.

---

## Open questions

### Should `GetPowHashOnce()` rewind when CTAM's trunk is ahead of BNG's tip?

Today it cannot (§1 above), and every header arriving in that window gets *cannot tell*. The window
is real outside tests: a sibling header at height H from a peer, arriving between our own commit at
H and the connect, is one. It self-heals — the block connects, the tip catches up, a refetch
succeeds — so nothing is wrong, it is just a wasted round trip and a needless "cannot tell".

Closing it looks small: drop the `expected_parent_index == nullptr` requirement from
`direct_historical_parent`, so any parent below the observed trunk height is a rewind candidate.
The safety argument is that `RewindBranch` is given both endpoints and the daemon validates them
against its own journal, so a parent that is not on the trunk's history is rejected there and comes
back as cannot-tell — the same answer we give now, just after one round trip instead of none. The
`rewind_usable_depth` and `rewind_height < status.bng_height` guards are unchanged.

Not done: it changes when verification says "cannot tell" versus derives a digest, which is
consensus-adjacent, and nothing currently needs it — the mined-block paths hand the digest over
instead. Decide it on its own merits, not as test fallout.

## Known-stale fixtures, not currently reached by ctest

- `kernel/chainparams.cpp` regtest `m_assumeutxo_data`, heights **200** and **299**: still SHA256d
  block hashes from before the id change. Reached only by `src/test/fuzz/utxo_snapshot.cpp` and
  `feature_assumeutxo.py`. Regenerate from CTAM-mined regtest chains before trusting either.
  (Height 110 was regenerated and `validation_chainstate_tests` passes.)
- `bitcoinkernel` / `bitcoin-chainstate` do not build on this branch: `validation.cpp` reaches
  `gArgs` (`-ctamtestdiffbits`) and `node::CtamMiningBackend::GetPowHash`, neither of which is in
  the kernel library. Both targets default to `OFF`, so ctest is unaffected. This is a layering
  decision, not a test failure.

---

## Session log — 2026-08-03

The pass that took the C++ suite from six failures and one apparent hang to **158/158 in 966s**.
Kept as a record of how each one was found; the sections above are the durable version.

### Seven patterns

Numbered as in "What the `GetPowHash()` contract broke" above.

1. **Between mining a block and connecting it, CTAM's trunk is ahead of BNG's tip.** Aborted ~20
   suites through `TestChain100Setup` alone. Fixed by threading the mined digest through
   `ProcessNewBlock`/`AcceptBlock`'s existing `known_pow_hash`, plus a new
   `ProcessNewHashedHeaders(std::span<const HashedHeader>)` for the bare-header case.
2. **Checks that re-derived an id are gone.** `blockmanager_readblock_hash_mismatch` →
   `blockindex_stored_id_must_match_db_key`, aimed at `LoadBlockIndexGuts()`, where the guarantee
   moved.
3. **Predicates that identified genesis by hashing.** `CheckSignetBlockSolution()` now tests
   `hashPrevBlock.IsNull()` — which a synthetic `CBlock{}` satisfies.
4. **Legacy 80-byte-header test vectors.** Four bench files read `block413567.raw` unconverted;
   added `BngBlockVectorFromLegacyBytes()`.
5. **A CTAM invariant that never was one.** `branch_key != 0` does not mean a branch was retained.
6. **A mock that stalls its own event loop cannot make a client time out.** `MockReply` gained
   `drop`.
7. **Regtest's bech32 HRP is `bngr`, not `bcrt`.** `ADDRESS_BCRT1_UNSPENDABLE` →
   `ADDRESS_REGTEST_UNSPENDABLE`.

### Two conclusions that had to be retracted mid-session

Both were stated confidently before being checked. Worth keeping as a reminder of what that costs.

- **The three `***Timeout`s were the Mac sleeping, not the tests.** `pmset -g log` shows sleeps of
  913s / 941s / 956s beginning at the same seconds as the three timeouts, and the daemon logged
  `elapsed_ms=574` across 955s of wall clock — a suspended process's monotonic clock does not
  advance. All three pass in 66s / 64s / 39s with sleep inhibited. Hence the `caffeinate` note
  under "Note on running the suite".
- **The id *can* be anchored after mining; §1's first wording said it could not.**
  `GetPowHashOnce()` has a rewind path for exactly that shape. It never fires because every rewind
  target derives from `observed_trunk_index = active_tip->GetAncestor(status.bng_height)`, and
  post-mine the trunk names a block *above* the tip that BNG has not indexed yet. That is a gap in
  anchor resolution, not a cost and not a limit — written up under "Open questions" with a proposed
  one-line change, deliberately not applied.

Also updated `GetPowHash-contract.md`'s status block, which still claimed `GetHash()` returns SHA256d.

### Left open

Recorded above, not addressed here: the assumeutxo hashes for regtest heights 200 and 299, the
`bitcoinkernel` layering violation, and the functional suite, which has not been run since the block
id became a digest.