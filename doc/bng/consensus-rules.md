# BNG consensus rules: what takes a lock, and what does not

Reference note. BNG (the C++ node, this repo) and CTAM (the Rust daemon,
`/ctam`) are one application split across a process boundary. This document
states which consensus operations need mutual exclusion on either side of that
boundary, which do not, and where every lock in the picture is created and why.

It exists because the inherited Bitcoin Core code takes `cs_main` in far more
places than BNG's consensus actually requires, and because the CTAM round-trip
was added *inside* one of those places. The result reads as if hashing needs the
global chainstate lock. It does not.

CTAM lives in a **separate repository**, so paths written `ctam:src/…` below are
relative to the CTAM repo root and are not clickable from here. BNG paths are.

Companion documents: [`diagrams/lock-analysis/`](diagrams/lock-analysis/README.md)
for the per-file `cs_main` census and the call trees behind §5 and §8, with the
tooling to reproduce them; [`doc/ctam/ctam-branches-vs-trunk.md`](../ctam/ctam-branches-vs-trunk.md)
for the state model; [`diagrams/lock-analysis/w4-lock-scope/`](diagrams/lock-analysis/w4-lock-scope/README.md)
for the `cs_main` verify window told as diagrams; and
[`gip/accepted/GIP-0003-dual-mining-difficulty/spec/03-block-identity.md`](gip/GIP-0003-dual-mining-difficulty/spec/03-block-identity.md)
for the two-hash rule restated below in §1.

---

## 0. Layers and vocabulary

Read this before any flow; three words are overloaded and the overload is the
source of most of the confusion.

| Term | BNG layer (C++ node) | CTAM layer (Rust daemon) |
|---|---|---|
| **block** | a BNG block, identified by `CBlockHeader::GetHash()` | not a concept; CTAM sees opaque work bytes plus a `(bng_height, bng_block_hash)` label |
| **branch** | a side chain in the block tree — a competing sequence of BNG blocks | a **sparse overlay** over the trunk: a first-level lookup table consulted before the trunk's bits. Many branches per BNG block; forkable; disposable |
| **trunk** | no equivalent — the closest analogue is "the active chain" | the one committed backing bit-state. Advanced only by `POST /branches/{key}/commit` |

The CTAM trunk is a **mirror of BNG's active chain**, one commit per block. It
is a derived cache, never authoritative: if it is wrong, the node repairs it by
replaying headers, and consensus outcomes do not depend on repair having
happened yet.

A **CTAM branch is not a BNG branch.** Verifying a single header on a side chain
creates and destroys several CTAM branches. That asymmetry is why "branch" alone
is never a sufficient word in this codebase.

---

## 1. Two hashes, and why `GetHash()` "doesn't work"

BNG has two distinct hashes with different consensus jobs. Conflating them is
the second-largest source of confusion after locking, and the two are related:
people reach for `cs_main` because they think the identity hash is somehow
chain-state-dependent.

**Identity hash** — `CBlockHeader::GetHash()`, [`src/primitives/block.cpp:12`](../../src/primitives/block.cpp#L12).
An ordinary `HashWriter` (SHA256d) over the 119-byte serialized BNG header. It
is a **pure function of the header bytes**. No lock, no chainstate, no CTAM, no
daemon. It identifies a block: `hashPrevBlock` linkage, block-index keys, relay
inventory, the `bng_block_hash` label BNG hands to CTAM.

**Proof-of-work hash** — the CTA-SHA256 digest. *This* is the stateful one:

```text
pow_hash = CTA-SHA256(serialized_header, parent CTAM state)
```

Two arguments, not four. GIP-0003 moved the whole difficulty triple *into the
header*: `nBits`, `nMajorWorkCtxSize`, and `nMinorWorkRounds` are serialized
fields ([`src/primitives/block.h:52`](../../src/primitives/block.h#L52)), and the
bytes BNG hands the daemon are that serialization and nothing else
([`src/crypto/ctam_mining.cpp:28`](../../src/crypto/ctam_mining.cpp#L28)). The
digest already commits to all three. Listing them as parameters would name the
same bytes twice.

The REST request *does* carry them separately — `energy_difficulty`,
`context_size_difficulty`, `injection_rounds_difficulty`
([`src/crypto/ctam_client.cpp:618`](../../src/crypto/ctam_client.cpp#L618)) — and
that DTO is where "so is `nBits` an input to the hash?" comes from. It is not.
CTAM cannot parse a BNG header; `payload_hex` is opaque bytes to it, so anything
the daemon must *act on* has to be restated out of band:

| Header field | Sent out of band as | What the daemon does with it |
|---|---|---|
| `nMinorWorkRounds` | `injection_rounds_difficulty` | the one true operand — the injection-round count (`ctam:src/server/rest/crypto.rs:150`) |
| `nMajorWorkCtxSize` | `context_size_difficulty` | precondition — must equal the selected branch's `context_size` or the request is `422` (`ctam:src/server/rest/crypto.rs:247`). It shapes the digest by selecting *which* state the masks are drawn from, not as a mixed-in value |
| `nBits` | `energy_difficulty` | on this endpoint, **nothing** — `post_cta_sha256` never reads the field (`ctam:src/server/rest/crypto.rs:233-287`). §1.1 has the endpoint where it does matter |

`nBits` is never an input on the hashing path. Its consensus job is the
*comparison on the other side* — `DigestMeetsTarget(digest, nBits)`
([`src/node/ctam_miner.cpp:66`](../../src/node/ctam_miner.cpp#L66),
[`:673`](../../src/node/ctam_miner.cpp#L673)), the pure compact-target
arithmetic of §3. A target, not an operand.

It cannot be computed in-process — there is no local CTA-SHA256 — so BNG asks
the daemon (`POST /crypto/cta_sha256`). There is deliberately **no**
`header.GetPoWHash()`: a zero-argument member would hide the parent-state
dependency.

So the inherited pattern

```cpp
while (!CheckProofOfWork(header.GetHash(), header.nBits, params)) ++header.nNonce;   // NOT BNG
```

is not BNG proof verification at all — it compares the *identity* hash against
the target. Anywhere that pattern survives, it is legacy scaffolding, not
consensus. `CheckProofOfWork(pow_hash, nBits, params)` itself is fine and stays:
it is pure compact-target arithmetic over a `uint256` handed to it.

Neither hash requires a lock to compute. One needs bytes; the other needs bytes
plus a named CTAM base.

### 1.1 Hashing is not mining — and neither one runs in BNG

The formula above computes **one** digest. That is not how a block is found, and
the distinction matters here because the two operations are different endpoints
with different rules about the very difficulty fields just discussed. §2 states
"all mining happens on the server" as a corollary; this is the mechanism.

| | `POST /crypto/cta_sha256` | `POST /mining` |
|---|---|---|
| does | one digest over the bytes exactly as given | searches `[nonce_start, nonce_end]`, rewriting the nonce in place at `nonce_offset` |
| shape | synchronous; returns `digest_hex` | asynchronous job; returns `job_id`, BNG polls `GET /mining/{job_id}` |
| `energy_difficulty` | ignored | **the stop condition** — each candidate digest is compared against the target derived from it (`ctam:src/server/rest/mining.rs:139`) |
| who grinds | nobody | the daemon's worker |
| BNG entry point | `PostCtaSha256Message` | `StartMiningJob` / `GetMiningJob` / `StopMiningJob` ([`src/crypto/ctam_client.h:315-323`](../../src/crypto/ctam_client.h#L315-L323)) |
| used for | header **verification** | header **solving** |

BNG's mining thread never hashes and never iterates a nonce. `SolveHeader`
([`src/node/ctam_miner.cpp:243-306`](../../src/node/ctam_miner.cpp#L243-L306))
builds the work bytes, posts one nonce range, then sleeps and polls with backoff
until the job is terminal. Its only other move is `StopMiningJob`, on interrupt
or a tip move.

The two calls then meet: the winning nonce is written into a copy of the header
and re-hashed **once** through the ordinary single-digest path, and the branch is
committed only if that independent digest both matches the job's and clears the
target ([`src/node/ctam_miner.cpp:351-368`](../../src/node/ctam_miner.cpp#L351-L368)).
Verification uses that same single-digest path and never `/mining` — a verifier
is handed the nonce and has nothing to search
([`src/node/ctam_miner.cpp:662-683`](../../src/node/ctam_miner.cpp#L662-L683)).

So the difficulty triple is a genuine *search* parameter in exactly one place:
the mining call, where `energy_difficulty` tells the worker when to stop.
Everywhere else it restates bytes the digest already covers. (A legacy blocking
variant, `POST /crypto/mine_csha256` / `MineCSHA256`, survives in the client, but
no consensus path calls it — see
[`src/bitcoin-util.cpp:142`](../../src/bitcoin-util.cpp#L142).)

---

## 2. The rule, in one sentence

> **Hashing is pure. Committing is not. Locks belong to the commit path.**

Corollaries, each of which is checkable by grep:

- **Verification is throwaway by construction.** Most headers a node checks will
  never be adopted. Verification forks a CTAM branch, hashes on it, reads the
  digest, and discards the branch. Nothing shared is touched, so there is
  nothing to serialize and nothing to undo.
- **Verification never mutates the CTAM trunk.** Not directly, not by resize,
  not by commit. `VerifyHeaderOnce` reaches only `Status`, `GetBranch`,
  `CreateBranch`, `RewindBranch` (a *branch* rewind), `PostCtaSha256Message`,
  `DeleteBranch` — see [`src/node/ctam_miner.cpp:427-746`](../../src/node/ctam_miner.cpp#L427-L746).
  None of those is a trunk write.
- **Verification never mines and never extends the BNG chain.** It returns a
  five-way verdict (`VALID`, `INVALID_HEADER`, `BRANCH_STATE_MISMATCH`,
  `TRUNK_MOVED`, `BACKEND_UNAVAILABLE`) and nothing else. Block acceptance is a
  separate, later decision made by `AcceptBlockHeader` / `ActivateBestChain`.
- **All mining happens on the server.** BNG posts a nonce range and polls; the
  daemon's worker grinds. BNG's mining thread does no hashing of its own. §1.1
  has the endpoint-level mechanism and why it is not the same call as hashing.
- **The trunk has exactly one writer discipline.** Four legal writers only:
  mine-commit, connect, disconnect, startup/repair reconcile. All of them go
  through `GetCtamTrunkMutex()`.

---

## 3. Operations that require NO lock

These need no `cs_main`, no CTAM trunk mutex, no daemon-side write lock. Where
the code today holds one anyway, §8 says so explicitly.

1. **Computing a block identity hash** — `CBlockHeader::GetHash()`,
   `CBlock::GetHash()`, `GetBlockHash()`. Pure over header bytes.
2. **Computing a merkle root** — `BlockMerkleRoot`, `BlockWitnessMerkleRoot`,
   and `CheckMerkleRoot`. Pure over the transaction vector.
3. **Compact-target arithmetic** — `CheckProofOfWork(pow_hash, nBits, params)`,
   `GetBlockProof`, `CalculateClaimedHeadersWork`, `CompactTargetFromBits`,
   `DigestMeetsTarget`. Pure integer math over values already in hand.
4. **Context-free header checks** — `CheckBlockHeader`
   ([`src/validation.cpp:3966`](../../src/validation.cpp#L3966)): serialized
   size, `nMajorWorkCtxSize` floor and consensus maximum, `nMinorWorkRounds`
   fixed value. Deliberately carries no lock annotation.
5. **Context-free block checks** — `CheckBlock`
   ([`src/validation.cpp:4067`](../../src/validation.cpp#L4067)) and
   `IsBlockMutated`. Structure, merkle, size, coinbase shape.
6. **The P2P headers prefilter** — `HasValidProofOfWork`
   ([`src/validation.cpp:4173`](../../src/validation.cpp#L4173)), reached from
   `PeerManagerImpl::CheckHeadersPoW`
   ([`src/net_processing.cpp:2482`](../../src/net_processing.cpp#L2482)) with no
   lock held. `ProcessHeadersMessage` first snapshots the known parent, active
   tip, and period requirement under a brief `cs_main` acquisition. Eligible
   same-period batches then bind all three work fields through the header-only
   `CheckHeaderProofOfWork`; the enumerated cannot-prefilter cases retain only
   compact-target sanity. No CTA-SHA256 digest is claimed at this stage.
7. **Computing a CTA-SHA256 digest, on either side of the wire.** Server-side
   this is `cta_sha256_digest_payload(&mut branch, &trunk, …)`
   (`ctam:src/server/rest/crypto.rs:158`): a pure function of
   `(&TrunkState, &mut BranchState, payload)`. It reads the trunk and writes
   only a branch the caller already owns exclusively. The mining worker proves
   the point — it hashes holding only a **read** lock
   (`ctam:src/server/rest/mining.rs:322`).
8. **Deciding whether a digest meets a target.** A byte comparison, both sides.
9. **Walking `pprev` ancestry on an existing `CBlockIndex`.** `pprev` is
   immutable once set, so `LastCommonAncestor` and manual `walk = walk->pprev`
   loops are lock-free — but see rule 4 of §4: *obtaining* the starting index
   from the block map is not.
10. **Reading the CTAM daemon's own view** — `GET /status`, `GET /health`,
    `GET /branches/{key}`. Server-side these take the machine **read** lock, so
    they never block on each other.
11. **Building CTAM work bytes from a header** — `BuildCtamHeaderMiningWork`,
    `BuildCtamDifficulty`. Pure serialization.
12. **Difficulty-schedule math given the inputs** — `CalculateNextWorkRequired`
    and the exponent quantization in `GetNextCtamMajor`, once the two ancestor
    indices have been fetched.

**The load-bearing statement, restated:** *validating or computing a hash needs
no lock, on the client or on the server; it does not mutate the CTAM trunk; it
does not mine; and it does not add a block to the BNG chain.*

---

## 4. Operations that DO require a lock

1. **Reading or mutating the block index map** — `m_block_index`
   ([`src/node/blockstorage.h:277`](../../src/node/blockstorage.h#L277)) is
   `GUARDED_BY(cs_main)`. `LookupBlockIndex`, `AddToBlockIndex`, and every
   `CBlockIndex` field that changes after construction (`nStatus`, `nFile`,
   `nDataPos`, `nUndoPos` — [`src/chain.h:156-184`](../../src/chain.h#L156-L184))
   are behind it. This is the real reason `ContextualCheckBlockHeader` holds
   `cs_main`.
2. **Reading or mutating chainstate** — `m_active_chainstate`, `m_chain`, the
   coins views (`m_dbview`, `m_cacheview`), `m_best_header`, `m_best_invalid`.
   All `GUARDED_BY(::cs_main)` in [`src/validation.h`](../../src/validation.h).
3. **Connecting, disconnecting, or invalidating a block** — `ConnectBlock`,
   `ConnectTip`, `DisconnectTip`, `ActivateBestChain`, `InvalidateBlock`. These
   move the tip; the whole point of `cs_main` is that no reader sees a torn tip.
4. **Ancestry resolution that starts from a hash** —
   `chainman.m_blockman.LookupBlockIndex(hash)`, `chain.Tip()`,
   `tip->GetAncestor(h)`. Getting *into* the tree needs the map held; walking it
   afterwards does not (§3 rule 9). `GetMedianTimePast()`, `GetNextWorkRequired`
   and `GetNextCtamMajor` all fall here — they walk ancestry from an index.
5. **Committing a CTAM branch to the trunk** — `GetCtamTrunkMutex()`, held
   across the whole read-status-then-mutate sequence so a mining commit and a
   tip-movement commit cannot interleave against the daemon. Call sites:
   `SolveHeader`'s precondition and winner commit
   ([`src/node/ctam_miner.cpp:258`](../../src/node/ctam_miner.cpp#L258), `:346`)
   and every `CtamNodeSync` method
   ([`src/node/ctam_sync.cpp`](../../src/node/ctam_sync.cpp): `:209`, `:223`,
   `:239`, `:286`, `:333`, `:436`, `:454`, `:477`).
6. **Rewinding, resetting, or resizing the CTAM trunk.** Same mutex, same
   reason. A resize is a trunk write even though it changes no BNG height.
7. **The producer barrier before building a template** —
   `EnsureCtamProducerReady` ([`src/rpc/mining.cpp:174`](../../src/rpc/mining.cpp#L174)),
   called from `generateBlocks`, `generateblock`, `getblocktemplate`. Block
   *production* is the only consumer that genuinely requires `trunk == tip`; it
   takes `cs_main` briefly to snapshot the tip, drains the validation-interface
   queue off-lock, then takes the trunk mutex.
8. **Starting or stopping a mining job** — `g_active_mining_mutex` plus its
   condition variable ([`src/node/ctam_miner.cpp:132-134`](../../src/node/ctam_miner.cpp#L132-L134)).
   One job at a time per node; every trunk mutation waits for cancellation
   first via `WaitForCtamMiningCancellation()`.
9. **Mutating the retained verification-branch cache** —
   `g_verification_branches_mutex` ([`src/node/ctam_miner.cpp:128`](../../src/node/ctam_miner.cpp#L128)),
   a plain map guard, held for microseconds.
10. **Keeping a retained verification lineage alive across a headers batch** —
    `GetCtamVerificationGenerationMutex()`. See §8; this one is an
    *optimization's* lock, not verification's.
11. **Issuing any CTAM REST request** — `CtamRestClient::m_transport_mutex`
    ([`src/crypto/ctam_client.h:351`](../../src/crypto/ctam_client.h#L351)). One
    HTTP/1.1 connection must not carry interleaved requests. Unavoidable and
    request-scoped.
12. **Any daemon-side branch-registry bookkeeping** — the machine **write**
    lock. Creating, cloning, taking, reinserting, or deleting a branch mutates
    `m.branches`, so even the read-only `POST /crypto/cta_sha256` takes it
    (`ctam:src/server/rest/crypto.rs:242`). The *hash* did not need it; the
    registry entry did.
13. **Mempool, wallet, and net bookkeeping** — `CTxMemPool::cs`, `cs_wallet`,
    `m_nodes_mutex`, `cs_LastBlockFile`, and the per-peer mutexes. Inherited
    unchanged from Core; out of scope for BNG consensus.

---

## 5. Lock inventory — BNG client (C++)

| Lock | Declared | Kind | Guards | Why it exists |
|---|---|---|---|---|
| `cs_main` | [`src/kernel/cs_main.cpp:8`](../../src/kernel/cs_main.cpp#L8) | `RecursiveMutex`, global | block index map, chainstates, coins views, mutable `CBlockIndex` fields, net_processing peer/block-download state | Inherited from Core. The one global consistency boundary for "what chain are we on". ~135 `EXCLUSIVE_LOCKS_REQUIRED`, ~215 `LOCK(cs_main)` sites in `src/`. |
| `GetCtamTrunkMutex()` | [`src/node/ctam_miner.cpp:190`](../../src/node/ctam_miner.cpp#L190) | `Mutex`, function-local static | the *multi-request* trunk transaction against the daemon | BNG-added. The daemon serializes single requests already; this serializes read-status-then-mutate sequences so two writers cannot interleave. |
| `GetCtamVerificationGenerationMutex()` | [`src/node/ctam_miner.cpp:196`](../../src/node/ctam_miner.cpp#L196) | `Mutex`, function-local static | the retained verification-branch generation | BNG-added. Keeps a commit from clearing the branch cache between two headers of one ordered batch. |
| `g_verification_branches_mutex` | [`src/node/ctam_miner.cpp:128`](../../src/node/ctam_miner.cpp#L128) | `std::mutex` | `g_verification_branches` map | Plain container guard. |
| `g_active_mining_mutex` + `g_active_mining_cv` | [`src/node/ctam_miner.cpp:132`](../../src/node/ctam_miner.cpp#L132) | `std::mutex` + condvar | the single-active-job flag | Enforces one CTAM job per node and lets trunk writers wait for cancellation. |
| `CtamRestClient::m_transport_mutex` | [`src/crypto/ctam_client.h:351`](../../src/crypto/ctam_client.h#L351) | `std::mutex`, per client | the persistent libevent HTTP connection | One keep-alive socket cannot interleave requests. |
| `clients_mutex` | [`src/crypto/ctam_client.cpp:472`](../../src/crypto/ctam_client.cpp#L472) | `std::mutex`, function-local static | the endpoint → `weak_ptr<CtamRestClient>` registry | One client per endpoint per process. |
| `CTxMemPool::cs` | [`src/txmempool.h:367`](../../src/txmempool.h#L367) | `RecursiveMutex` | mempool | Core, unchanged. |
| `CConnman::m_nodes_mutex` | [`src/net.h:1460`](../../src/net.h#L1460) | `RecursiveMutex` | peer list | Core, unchanged. |
| `CWallet::cs_wallet` | [`src/wallet/wallet.h:461`](../../src/wallet/wallet.h#L461) | `RecursiveMutex` | wallet state | Core, unchanged. |
| `cs_LastBlockFile` | [`src/node/blockstorage.h:204`](../../src/node/blockstorage.h#L204) | `RecursiveMutex` | block file cursor | Core, unchanged. |
| `Peer::m_headers_sync_mutex`, `m_headers_presync_mutex`, `m_bloom_filter_mutex`, `m_tx_inventory_mutex` | `src/net_processing.cpp` | `Mutex` / `RecursiveMutex` | per-peer sync and relay state | Core, unchanged. |

Not locks, but part of the same coordination story:

- `g_ctam_tip_generation` ([`src/node/ctam_miner.cpp:131`](../../src/node/ctam_miner.cpp#L131))
  — an `std::atomic<uint64_t>` bumped by `ActiveTipChange`. The mining loop
  polls it to abandon a stale job. Lock-free by design.
- `CtamNodeSync::m_dirty` ([`src/node/ctam_sync.h:95`](../../src/node/ctam_sync.h#L95))
  — an `std::atomic<bool>`. A failed trunk write sets it; repair is lazy.
- CTAM's `expect_height` / `expect_block_hash` preconditions — **optimistic
  concurrency, not mutual exclusion.** A branch operation names the trunk
  generation it assumes; a moved trunk answers `409 tip-mismatch` and the caller
  rebuilds once. This is what lets verification hold no trunk lock at all.

---

## 6. Lock inventory — CTAM server (Rust)

There is exactly one.

| Lock | Declared | Kind | Guards | Why |
|---|---|---|---|---|
| `SharedMachine = Arc<RwLock<Machine>>` | `ctam:src/server/mod.rs:10`, constructed at `ctam:src/main.rs:159` | `tokio::sync::RwLock` | the entire `Machine`: trunk bits, branch registry, BNG checkpoint metadata, resize transitions, mining jobs | One process-wide state machine; async handlers need an async-aware lock. |

Read lock (`machine.read().await`) — `GET /status`, `GET /health`,
`GET /branches`, `GET /mining`, `GET /mining/{id}`, `GET /admin/state`, and
**the mining worker's hashing loop**.

Write lock (`machine.write().await`) — everything that touches the branch
registry or the trunk, including `POST /crypto/cta_sha256` (registry
bookkeeping, per §4 rule 12).

The trunk itself is written in exactly three places in
`ctam:src/state/machine.rs`:

| Site | Operation |
|---|---|
| `:1573` | `self.trunk.xor_from_branch(&branch)` — the commit; the only data-path write |
| `:958` | `reset_state` — `self.trunk = self.initial_trunk()` |
| `:919` | `load_state` — swap in a persisted trunk |

plus `resize_context` (`:1819`), which reshapes the backing bit-vector. Every
one of those is behind the write lock. **No hashing path is among them.**

**A commit's blast radius is total, and correct.** Committing a branch destroys
every other live branch — the next call against one answers `409`, not `404`.
That is not a limitation to work around: an overlay whose base has moved has no
base left to interpret it against. It is also exactly why verification retries
by rebuilding rather than by locking.

---

## 7. Lock ordering, and why there is no deadlock cycle

Two BNG-added locks plus `cs_main` could in principle form a cycle. They do not,
because of one asymmetry that is easy to break accidentally and worth stating
plainly:

| Path | Order taken |
|---|---|
| Validation (`ContextualCheckBlockHeader` → `VerifyHeaderOnce`) | `cs_main` → verification-generation mutex. **Never takes the trunk mutex.** |
| Commit (`CtamNodeSync::CommitConnectedBlock`, `SolveHeader`'s tail) | `cs_main` → verification-generation mutex → *release `cs_main`* → trunk mutex |
| Reconcile (`EnsureCtamAlignedTo`) | trunk mutex → brief `WITH_LOCK(::cs_main, …)` snapshots of immutable ancestry |

**The invariant: no path takes `cs_main` while holding the trunk mutex and then
waits on it, and no validation path takes the trunk mutex at all.** Reconcile is
the only place that acquires the two in trunk-first order, and it does so only
for short `WITH_LOCK` snapshots that cannot block on a CTAM round-trip. This is
recorded on `GetCtamTrunkMutex()`'s declaration
([`src/node/ctam_miner.h:79-85`](../../src/node/ctam_miner.h#L79-L85)) — treat
that comment as normative when adding a call site.

The reason validation gets away with taking no trunk lock is §5's last bullet:
it uses **optimistic concurrency** (`expect_height` / `expect_block_hash`, then
rebuild once on `409 tip-mismatch`) rather than mutual exclusion. That is correct
precisely because the work it would lose is throwaway and cheap to redo.

Note also `cs_main` is a `RecursiveMutex`: re-entrant acquisition on one thread
is legal and common in inherited code. It does not rescue you from a genuine
two-lock cycle across threads.

---

## 8. Where the code deviates from the rule today

Four honest exceptions. None contradicts §3. The first three are locks held for
something *other* than the hash; the fourth is a purity deviation of a different
kind, recorded here because it belongs in the same audit.

**8.1 The verify round-trip runs under `cs_main`.** `ContextualCheckBlockHeader`
([`src/validation.cpp:4239`](../../src/validation.cpp#L4239)) opens with
`AssertLockHeld(::cs_main)` because it walks block ancestry —
`GetNextWorkRequired(pindexPrev)`, `GetNextCtamMajor(pindexPrev)`,
`pindexPrev->GetMedianTimePast()`. Those are cheap in-memory reads of a
`GUARDED_BY(cs_main)` map and genuinely need it. The CTAM round-trip was added
inside that function at [`:4257`](../../src/validation.cpp#L4257) and **inherited
the lock by position, not by requirement**.

Worse, the scope is a whole batch: `ProcessNewBlockHeaders`
([`src/validation.cpp:4432`](../../src/validation.cpp#L4432)) takes `LOCK(cs_main)`
once and loops over every header inside it. So a headers message means N
blocking HTTP round-trips under the global lock.

Meanwhile `CommitConnectedBlock` — the genuinely destructive path — holds
`cs_main` for exactly two instructions
([`src/node/ctam_sync.cpp:236-238`](../../src/node/ctam_sync.cpp#L236-L238)) and
does its REST work with nothing held. **That asymmetry is the thing to fix.**
It is tracked as `W4` in
[`gip/accepted/GIP-0003-dual-mining-difficulty/open-work-items-post-reorg.md`](gip/GIP-0003-dual-mining-difficulty/STATUS.md);
the mechanics landed (connection reuse, per-call timeout, five-way failure
taxonomy) but the hoist verdict is not written down.

Note what is *not* claimed: nobody has measured this causing contention. The
earlier assertion that it caused RPC timeouts was retracted. The case for
changing it is shape and consistency, not a measured bug.

**8.2 `VerifyHeaderOnce` takes the verification-generation mutex.** Not because
hashing needs it, but because the verifier keeps a *cache*: it posts with
`keep_branch: true` and stores the result in `g_verification_branches`, so
header N+1 clones from header N's branch instead of rebuilding from the trunk.
That cache is precisely what a commit destroys. A pure `keep_branch: false`
verify would need no lock at all. The cache buys O(1) incremental hashing down a
batch and pays in lock coupling — a deliberate trade, worth naming as one.

The gate works like this: a commit crosses `cs_main` *in order to* acquire the
generation mutex underneath it ([`src/node/ctam_sync.cpp:236`](../../src/node/ctam_sync.cpp#L236)),
so while `ProcessNewBlockHeaders` holds `cs_main` across its batch, no commit can
reach the generation mutex and clear the lineage mid-batch. `cs_main` is acting
as a **gate**, not as the thing being protected. Any hoist must preserve that
invariant or give it up on purpose.

**8.3 The off-tip verify path really does need `cs_main`.** When the header's
parent is not the trunk tip, `VerifyHeaderOnce` reconstructs lineage from the
block index: `active_tip_index->GetAncestor(...)`, `LastCommonAncestor(...)`, and
a `walk = walk->pprev` loop inside `replay_known_lineage`
([`src/node/ctam_miner.cpp:534-658`](../../src/node/ctam_miner.cpp#L534-L658)),
interleaved with one daemon round-trip per lineage block.

So one function under one lock scope does two jobs at different altitudes: a
stateless digest check that needs no chainstate, and a lineage reconstruction
that needs it throughout. The split in §9 follows that line.

**8.4 One acceptance decision still reads local trunk position.**
`VerifyHeaderOnce` short-circuits to `VALID` when the trunk already sits on the
header being verified ([`src/node/ctam_miner.cpp:449`](../../src/node/ctam_miner.cpp#L449)).
`trunk-write-discipline.md` §3 asks for this to go — acceptance must not vary
with local daemon state. It is still present and pinned by a test, so it is a
standing decision rather than an oversight. Flagged here because it is the one
place where a *validation* verdict depends on a *mutable local* fact.

---

## 9. Reducing locking: the shape this points at

Not a plan, a direction. Put §3, §8.2 and §8.3 together and the question stops
being "hoist or don't":

1. **The pure tuple half has moved.** `ProcessHeadersMessage` resolves the first
   parent and active period before `CheckHeadersPoW`; the lock-free
   `HasValidProofOfWork` call then binds eligible batches to that trusted tuple.
   The remaining decision is whether the stateless CTAM half — header bytes plus
   `GET /status`, `keep_branch: false` — should also move earlier. The trunk-match
   test could then reject a header not building on the trunk tip without hashing.
2. **Apply snapshot-then-replay to the ancestry-dependent half.** Collect what
   is needed under a brief `cs_main`, release, replay lock-free. This is not
   hypothetical — the commit path already does exactly this, at
   [`src/node/ctam_sync.cpp:165`](../../src/node/ctam_sync.cpp#L165) and
   [`:190`](../../src/node/ctam_sync.cpp#L190):
   `WITH_LOCK(::cs_main, return CollectHeadersAfter(base, target))`, then replay
   against the daemon with nothing held.
3. **Decide the retained-branch cache explicitly.** Keep it and keep the
   `cs_main` gate that protects it, or drop it and gain a lock-free verify.
   Either is defensible; leaving it implicit is what keeps getting
   rediscovered as a bug.

Whichever way those land, the rules in §3 and §4 do not change. They describe
what the operations *need*, and that is a property of BNG's consensus, not of
where the calls currently sit.
