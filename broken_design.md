
# Broken design

## 1. Broken locks

Written: [doc/bng/consensus-rules.md](doc/bng/consensus-rules.md) (418 lines), indexed from doc/bng/README.md.

### What it says

The rule (§2): Hashing is pure. Committing is not. Locks belong to the commit path.

§3 — 12 operations that need no lock, headlined by the statement you asked for: computing or validating a hash needs no lock on either side, does not mutate the CTAM trunk, does not mine, and does not extend the BNG chain. Verified against the code — VerifyHeaderOnce reaches only Status, GetBranch, CreateBranch, RewindBranch (branch, not trunk), PostCtaSha256Message, DeleteBranch. None is a trunk write.

§4 — 13 operations that do, split between what genuinely needs cs_main (the block-index map is GUARDED_BY(cs_main), so ancestry resolution really does need it) and what needs the BNG-added CTAM mutexes.

§5/§6 — the complete inventory. Client: cs_main plus 6 BNG-added locks plus the inherited Core ones, each with declaration site and rationale. Server: exactly one, Arc<RwLock<Machine>>, and the trunk is written in exactly three places in machine.rs (:1573 commit, :958 reset, :919 load) — no hashing path among them.

§7 — lock ordering, since you mentioned stalemates. There's no cycle: validation takes cs_main → generation mutex and never the trunk mutex; commit crosses cs_main then releases it before taking the trunk mutex; reconcile takes trunk-first but only for short non-blocking WITH_LOCK snapshots.

### Two things worth flagging
Your instinct is right, and the repo already documents why. The w4-lock-scope diagram deck in your working tree makes the same case: the read-only verify holds cs_main across N blocking HTTP round-trips (ProcessNewBlockHeaders locks once for the whole batch), while the destructive commit holds it for two instructions. The CTAM call inherited the lock by position, not by requirement — it was added inside ContextualCheckBlockHeader, which needs cs_main for retarget ancestry walks. I recorded this as §8.1 rather than restating it as new.

> But two deviations are real and not fixable by "just remove the lock" (§8.2, §8.3). The verifier caches retained branches (keep_branch: true) so header N+1 clones from header N — that cache is exactly what a commit destroys, and cs_main is acting as the gate that protects it. And the off-tip path genuinely reads the block index (GetAncestor, LastCommonAncestor, walk->pprev) interleaved with round-trips. So §9 points at a split along the line the code already draws, not a blanket unlock.

I did not resolve the open W4 verdict — that's a decision, and the audit record is explicit that the contention claim behind it was asserted without measurement and retracted. The doc says so rather than implying a performance bug exists.

---

## 2. Missing doc/ctam/ - completed/fixed

- [x] Missing client-facing documentation for the CTAM server -> write it under `doc/ctam/`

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

## 3. Confusion around CheckProofOfWork called by HasValidProofOfWork

- [ ] Cheap, stateless anti-DoS pre-filter for a batch of headers received from a peer

    ->  `HasValidProofOfWork()` ([validation.cpp:4158](src/validation.cpp#L4158)) is
        called from `PeerManagerImpl::CheckHeadersPoW()` ([net_processing.cpp:2482](src/net_processing.cpp#L2482)) as a cheap anti-DoS pre-filter
    -> But this needs some serious redesign based on : doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/
    HasValidProofOfWork-vs-ContextualCheckBlockHeader.md

- [ ] There is more surface-level confusion around `CheckProofOfWork()` called by `HasValidProofOfWork()` vs `CheckCtamProofOfWork()` called by `ContextualCheckBlockHeader()`. See [unified-pow-check.md](doc/bng/gip/accepted/GIP-0003-dual-mining-difficulty/unified-pow-check.md)


## 4. Confused identity hash vs PoW hash in CTAM header verification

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

