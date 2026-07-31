# Following `cs_main` down: a call-tree analysis

Analysis record, 2026-07-31. Where `cs_main` is acquired across the BNG tree,
what runs inside each scope, and what that means for the CTAM round-trip.

Normative conclusions live in [`doc/bng/consensus-rules.md`](../../consensus-rules.md).
This document is the *evidence* behind them, with the tooling to reproduce it.

---

## The question that started it

The obvious first move is to grep:

```sh
find ./ -name '*.cpp' | grep -v /test/ | xargs grep cs_main
```

That produces a wall of output and one strong impression: **`cs_main` is
everywhere.** The impression is half right and the number is wrong by a factor
of three, in a way that matters — because it hides which of those lines actually
*cost* anything at runtime.

Two problems with the grep. It misses `*.h`, where most of the annotations live
(`validation.h` alone has 102 mentions and *zero* lock acquisitions). And it
treats six unrelated constructs as one thing.

## 1. The census: 643 mentions, 204 acquisitions

Classifying every mention across 45 non-test files:

```text
LOCK / LOCK2(cs_main)                150   <-- opens a scope; real runtime cost
WITH_LOCK(cs_main, expr)              54   <-- opens a scope, expression-length
                                     ---
                                     204   ACTUAL ACQUISITIONS

EXCLUSIVE_LOCKS_REQUIRED(cs_main)    152   <-- compile-time contract, zero cost
AssertLockHeld(cs_main)              103   <-- debug assertion
GUARDED_BY(cs_main)                   41   <-- data annotation, zero cost
LOCKS_EXCLUDED(cs_main)               24   <-- "must NOT hold this"
AssertLockNotHeld(cs_main)            14
comments / decls / other             105
                                     ---
                                     643   total mentions
```

**Two thirds of the noise is documentation, not locking.** The 152
`EXCLUSIVE_LOCKS_REQUIRED` annotations are Clang thread-safety attributes: they
declare *"my caller already holds this"* and compile to nothing. They are the
reason the codebase *looks* saturated with locking while the actual scope count
is a fifth of that.

This distinction is the whole point of the exercise. Deleting an
`EXCLUSIVE_LOCKS_REQUIRED` removes a compile-time check and changes no runtime
behaviour. Deleting a `LOCK` changes correctness. When someone says "there is too
much `cs_main` in this codebase," the actionable set is 204 lines, not 643.

## 2. Per-file matrix

Columns: `ACQ` = `LOCK()`, `W_LK` = `WITH_LOCK()`, `REQ` =
`EXCLUSIVE_LOCKS_REQUIRED`, `ASRT` = `AssertLockHeld`, `EXCL` =
`LOCKS_EXCLUDED`, `NOTH` = `AssertLockNotHeld`, `GUARD` = `GUARDED_BY`.

```text
file                                 ACQ  W_LK   REQ  ASRT  EXCL  NOTH GUARD   TOT
--------------------------------------------------------------------------------
validation.cpp                        26    10    29    62     1     6          155
validation.h                                      59     6     5          23    102
net_processing.cpp                    34     4    25     9     1     1    11     99
rpc/blockchain.cpp                    27    10     2     4           1           45
node/interfaces.cpp                   10     4     1                             22
node/blockstorage.cpp                  2     4     1    13                       22
node/blockstorage.h                              16                 3            20
node/ctam_sync.h                                        12                       17
chain.h                                1         4      4                 4      14
node/ctam_sync.cpp                     1     6                      1            14
rpc/mining.cpp                         7     2                      1            13
index/base.cpp                         4     3     1     1     2                 12
txmempool.h                                        5                             11
rest.cpp                               7     2                                    9
init.cpp                               5     3                                    9
rpc/rawtransaction.cpp                 5     2                                    7
node/chainstate.cpp                    2           4                              6
node/miner.cpp                         3     1                                    6
rpc/txoutproof.cpp                     5                                          6
node/ctam_miner.h                                                                 5
(+ 25 files with <5 mentions each)
--------------------------------------------------------------------------------
TOTAL                                150    54   152   103    24    14    41    643
```

Read the shape rather than the totals:

- **`validation.h`: 59 requirements, 23 guarded fields, 0 acquisitions.** This is
  the contract surface. It is pure declaration.
- **`validation.cpp`: 62 `AssertLockHeld` against 26 acquisitions.** More than
  twice as many functions assert the lock as take it — the signature of a file
  where one caller opens a scope and dozens of callees run inside it. That is
  the tree §4 draws.
- **`net_processing.cpp`: 34 acquisitions, the most in the tree.** Message
  handling is where lock scopes are *opened*, not where consensus lives.
- **`node/ctam_sync.h`: 12 `AssertLockNotHeld`/`LOCKS_EXCLUDED`, 0 acquisitions.**
  The BNG-added file is annotated almost entirely in the *negative*: its contract
  is "do not call me holding `cs_main`." That is deliberate and it is the
  asymmetry §5 examines.

## 3. Who opens a scope

204 acquisitions, 188 of them attributable to an enclosing function (the rest sit
at file scope or in constructs the parser does not model). Ranked:

```text
 14x  PeerManagerImpl::ProcessMessage                  net_processing.cpp
  6x  ChainstateManager::ActivateSnapshot              validation.cpp
  6x  ChainstateManager::PopulateAndValidateSnapshot   validation.cpp
  5x  getrawtransaction                                rpc/rawtransaction.cpp
  4x  Chainstate::ActivateBestChain                    validation.cpp
  4x  gettxoutproof                                    rpc/txoutproof.cpp
  3x  Chainstate::InvalidateBlock                      validation.cpp
  3x  ChainstateManager::LoadExternalBlockFile         validation.cpp
  3x  AppInitMain                                      init.cpp
  3x  scanblocks / getdescriptoractivity               rpc/blockchain.cpp
  3x  EnsureCtamProducerReady                          rpc/mining.cpp
  2x  ChainstateManager::ProcessNewBlock               validation.cpp
  2x  PeerManagerImpl::ProcessHeadersMessage           net_processing.cpp
  ...
```

The distribution is the expected one for a Core-derived tree: **P2P message
handling and RPC entry points open scopes; validation runs inside them.** No
consensus function acquires `cs_main` for itself. It is handed the lock.

That is exactly what makes the next section possible — and what made the CTAM
round-trip easy to add in the wrong place.

## 4. The descent: a `headers` message to a blocking socket

Here is the tree that matters. Rooted at `ProcessNewBlockHeaders`, following only
callees that require `cs_main`:

```text
ProcessNewBlockHeaders()   validation.cpp:4428   [OPENS cs_main @ 4432]
  |- AcceptBlockHeader()                          validation.cpp:4373
    |- ContextualCheckBlockHeader()               validation.cpp:4239
      |- CheckCtamProofOfWork()                   validation.cpp:107   *** BLOCKING REST ***
    |- AddToBlockIndex()                          node/blockstorage.cpp:211
```

Four levels, and the lock is taken once at the top:

```cpp
// src/validation.cpp:4428
bool ChainstateManager::ProcessNewBlockHeaders(std::span<const CBlockHeader> headers, ...)
{
    AssertLockNotHeld(cs_main);
    {
        LOCK(cs_main);                              // <-- 4432: opened ONCE
        for (const CBlockHeader& header : headers) {  // <-- for the WHOLE batch
            bool accepted{AcceptBlockHeader(header, state, &pindex, min_pow_checked)};
            ...
        }
    }
```

**The scope is the batch, not the header.** A `headers` message carrying N
headers performs N CTAM round-trips inside one `cs_main` hold.

Now follow past the annotation boundary. `CheckCtamProofOfWork` is the last
function in the chain that carries `EXCLUSIVE_LOCKS_REQUIRED(::cs_main)` — past
it, Clang's thread-safety analysis is blind, because `CtamMiningBackend` carries
no lock annotations at all:

```text
CheckCtamProofOfWork()   validation.cpp:107   [requires cs_main]
  |- VerifyHeader()                          node/ctam_miner.cpp:402
    |- VerifyHeaderOnce()                    node/ctam_miner.cpp:427
      |- GetCtamVerificationGenerationMutex()  node/ctam_miner.cpp:196
      |- Status()                            crypto/ctam_client.cpp:598  *** REST ***
      |    |- RequestJSON()                  crypto/ctam_client.cpp:570  *** REST ***
      |- GetBranch()                         crypto/ctam_client.cpp:687  *** REST ***
      |- CreateBranch()                      crypto/ctam_client.cpp:653  *** REST ***
      |- RewindBranch()                      crypto/ctam_client.cpp:722  *** REST ***
      |- PostCtaSha256Message()              crypto/ctam_client.cpp:603  *** REST ***
      |- DeleteBranch()                      crypto/ctam_client.cpp:703  *** REST ***
      |- GetAncestor()                       chain.cpp:88      <-- needs cs_main for real
      |- LastCommonAncestor()                chain.cpp:160     <-- needs cs_main for real
      |- BuildCtamHeaderMiningWork()         crypto/ctam_mining.cpp:28
      |- DigestMeetsTarget()                 node/ctam_miner.cpp:66
```

**Six distinct REST entry points are reachable under the global chainstate lock,
all converging on one function:**

```cpp
// src/crypto/ctam_client.cpp:570
UniValue CtamRestClient::RequestJSON(int method, std::string_view path, std::string_view body) const
{
    std::lock_guard lock{m_transport_mutex};   // second lock, nested under cs_main
    ...
    return RequestOnce(method, target, body);  // synchronous socket round-trip
}
```

So the true nesting on the header path is:

```text
cs_main  ->  GetCtamVerificationGenerationMutex()  ->  m_transport_mutex  ->  socket
```

Three locks and a network round-trip, held across an unbounded batch. And the
round-trip count is not one per header: on the off-tip path,
`replay_known_lineage` issues a `POST` and a `DELETE` *per rebuilt lineage
block*.

Note the two entries marked `needs cs_main for real`. `GetAncestor` and
`LastCommonAncestor` are the legitimate reason a *part* of this function holds
the lock — see §7.

## 5. The mirror image: what the destructive path does

Run the same tool on the path that actually mutates shared state:

```text
CommitConnectedBlock()   node/ctam_sync.cpp:215   [OPENS cs_main @ 236]
  |- WaitForCtamMiningCancellation()   node/ctam_miner.cpp:163
  |- GetCtamTrunkMutex()               node/ctam_miner.cpp:190
  |- EnsureCtamAlignedTo()             node/ctam_sync.cpp:87   [LOCKS_EXCLUDED cs_main]
    |- Status()                        crypto/ctam_client.cpp:598  *** REST ***
    |- AdminSaveState()                crypto/ctam_client.cpp:898  *** REST ***
    ...
```

It looks similar. It is the opposite. Read the source:

```cpp
// src/node/ctam_sync.cpp:234-239
std::unique_lock<Mutex> generation_lock{GetCtamVerificationGenerationMutex(), std::defer_lock};
{
    LOCK(::cs_main);            // 236
    generation_lock.lock();     // 237
}                               // 238  <-- cs_main RELEASED. Two instructions.
LOCK(GetCtamTrunkMutex());      // 239  <-- REST work happens from here, off-lock
```

**`cs_main` is held for two instructions and then released.** Every REST call on
this path runs with the global lock free. The file's own comment says why that is
safe:

```cpp
// src/node/ctam_sync.cpp:500-503
// Validation-interface callbacks run on a dedicated background thread,
// never with cs_main held (see CValidationInterface's class comment,
// validationinterface.h), which is what makes it safe to call the
// blocking-REST, !cs_main-required hooks below from here.
```

So the tree yields one clean finding:

| Path | Mutates shared state? | `cs_main` held across REST? |
|---|---|---|
| `VerifyHeader` (read-only) | **no** — forks a branch, hashes, discards | **yes**, for the whole batch |
| `CommitConnectedBlock` (destructive) | **yes** — moves the trunk, kills every branch | **no**, two instructions |

The read-only path holds the global lock longer than the destructive one. That
is the asymmetry, produced mechanically rather than argued.

Note also what §2's matrix predicted: `ctam_sync.h` is annotated almost entirely
with `LOCKS_EXCLUDED`/`AssertLockNotHeld`. The commit path's discipline is
written into its type signatures. The verify path has no annotations at all —
which is precisely how it drifted.

## 6. What this tooling cannot see

Stated plainly, because the tool produces confident-looking output and three
classes of its output are wrong.

**It is scope-unaware.** The walker treats a function as one region, so a
`LOCK(cs_main)` in a nested block that closes early looks identical to one held
across the whole body. Running a "is anything `LOCKS_EXCLUDED` reachable from a
lock scope?" query returns ~30 hits, and **the ones inspected are all false
positives** of exactly this kind. `CommitConnectedBlock` → `EnsureCtamAlignedTo`
is flagged, and §5 shows why it is fine: the `EnsureCtamAlignedTo` call is in the
`m_dirty` early-return branch, which returns before line 236 is ever reached.
Same for `submitheader` → `ProcessNewBlockHeaders`, where the acquisition is a
`WITH_LOCK(...)` expression that releases at the semicolon.

*Nothing in this document should be read as a detected lock-ordering bug.* Proper
detection needs scope-aware analysis, which means a real frontend
(`clang-query` / `clang-tidy`), not regexes.

**It resolves callees by short name.** `Status()`, `write()`, `reset()`,
`check()` exist on many classes; the tool picks one definition and labels the
guess `(ambiguous name)`. Entries so marked are unreliable. The CTAM chain in §4
was checked by hand against the source.

**It does not model virtual dispatch, function pointers, or templates.** The
validation-interface hop — `ConnectTip` queues a notification, and
`CtamChainNotifications::BlockConnected` runs later on another thread — is
invisible to it. That hop is the single most important control-flow edge in the
CTAM design, and no static tree here shows it.

**Brace counting ignores strings and comments.** A `{` inside a string literal
shifts the parser's idea of depth.

The tool is a *map for reading*, not a verifier. Every claim in §4 and §5 was
confirmed by opening the file.

## 7. What the analysis actually shows

1. **The lock is not held for CTAM's benefit.** `ContextualCheckBlockHeader`
   opens with `AssertLockHeld(::cs_main)` because its retarget math walks block
   ancestry — `GetNextWorkRequired(pindexPrev)`, `GetNextCtamMajor(pindexPrev)`,
   `pindexPrev->GetMedianTimePast()` — over `m_block_index`, which is
   `GUARDED_BY(cs_main)`. Those reads are cheap, bounded and genuinely need the
   map held still. The CTAM round-trip was added *inside* that function and
   **inherited the lock by position, not by requirement.**
2. **One function is doing two jobs at different altitudes.** A stateless digest
   check that needs no chainstate, and (on the off-tip path) a lineage
   reconstruction that walks `GetAncestor` / `LastCommonAncestor` / `pprev`
   interleaved with round-trips and needs `cs_main` throughout. One name, one
   lock scope, two altitudes.
3. **The lock-free prefilter slot already exists and is stubbed.**
   `HasValidProofOfWork` ([`validation.cpp:4173`](../../../../src/validation.cpp#L4173))
   is called from `CheckHeadersPoW` with no lock held, and currently passes an
   all-zeros digest because it has no parent lineage to work with.
4. **The snapshot-then-replay pattern is already in the tree.** The commit path
   does `WITH_LOCK(::cs_main, return CollectHeadersAfter(base, target))` at
   [`ctam_sync.cpp:165`](../../../../src/node/ctam_sync.cpp#L165) and `:190`,
   then replays against the daemon with nothing held. The read-only path could
   use the same shape.
5. **`cs_main` is also acting as a gate, not only as a guard.**
   `CommitConnectedBlock` takes `cs_main` *specifically in order to* acquire the
   generation mutex underneath it. Because `ProcessNewBlockHeaders` holds
   `cs_main` across a whole batch, a commit cannot clear the retained
   verification lineage mid-batch. That invariant is real and load-bearing: any
   hoist must preserve it or give it up on purpose.

**What is not shown:** that any of this causes measurable contention. Nothing
here is a measurement. The earlier claim that this round-trip caused RPC timeouts
was asserted without evidence and retracted. The case for changing the shape is
consistency, not a diagnosed bug — and §5's table is that case standing on its
own.

Tracked as `W4` in
[`open-work-items-post-reorg.md`](../../gip/accepted/GIP-0003-dual-mining-difficulty/open-work-items-post-reorg.md);
told as diagrams in [`w4-lock-scope/`](w4-lock-scope/README.md).

## 8. Reproducing this

Two standalone scripts, no dependencies beyond CPython 3:

```sh
# Per-file classification matrix (§1, §2). Writes a JSON row per mention.
python3 csmain.py /tmp/csmain.json

# Index mode: acquisition counts + ranked lock-scope openers (§3)
python3 tree.py

# Tree mode: follow only callees annotated as requiring cs_main
python3 tree.py ProcessNewBlockHeaders ActivateBestChain

# Follow ALL callees -- needed to cross the CTAM annotation boundary (§4)
FOLLOW_ALL=1 python3 tree.py CheckCtamProofOfWork
```

Both hardcode the tree root at the top of the file; edit `ROOT` if you run them
from a different worktree. They skip `test/`, `bench/` and the vendored subtrees
(`leveldb`, `secp256k1`, `crc32c`, `minisketch`, `univalue`).

Re-run after any change to the CTAM call path — §5's table is the number to
watch, and it is the one a refactor can silently invert.
