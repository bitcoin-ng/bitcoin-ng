# GIP-0003: Unified proof-of-work check

**Status**: proposed (design note)

Continues [`HasValidProofOfWork-vs-ContextualCheckBlockHeader.md`](HasValidProofOfWork-vs-ContextualCheckBlockHeader.md),
which establishes *what* a consensus-facing proof check must bind. This note
specifies *how* to collapse today's two comparators into one, and carries the
accepted byte-order bug fix (§3) that came out of that work.

**§7 is the tracking home for this activity.** Progress belongs there, not in
`broken_design.md` or a separate TODO.

Terminology follows the implemented model — one PoW function (CTA-SHA256,
always), with GIP-0003 alternating which dimension retargets each week: `nBits`
(energy) or `nMajorWorkCtxSize` (memory). The suite
[`README.md`](README.md) still describes an earlier `nMemBits` two-target model
that was never implemented; it is stale and should not be used as the vocabulary
source for this work.

---

## 1. What is wrong today

**Two comparators, neither aware of the other.**

| | `CheckProofOfWorkImpl` | `DigestMeetsTarget` |
|---|---|---|
| where | [`src/pow.cpp:266`](../../../../../src/pow.cpp) | [`src/node/ctam_miner.cpp:66`](../../../../../src/node/ctam_miner.cpp) |
| target from | `DeriveTarget` → `arith_uint256` | `CompactTargetFromBits` → `std::array<unsigned char, 32>` |
| enforces `powLimit` | **yes** | **no** |
| malformed `nBits` | returns `false` | **throws** `std::runtime_error` |
| hash interpreted as | **little-endian** (`UintToArith256`) | **big-endian** (lexicographic array compare) |

**The memory dimension is bound nowhere near the proof.** `nMajorWorkCtxSize` is
checked for equality against `GetNextCtamMajor(...)` in
`ContextualCheckBlockHeader` ([`src/validation.cpp:4252`](../../../../../src/validation.cpp)),
while the proof itself runs three statements later at `:4257`.

**The proof check consumes the header's own claims.** `VerifyHeaderOnce` builds
its CTAM difficulty with `BuildCtamDifficulty(header)`
([`src/node/ctam_miner.cpp:443`](../../../../../src/node/ctam_miner.cpp)) and then
compares the returned digest against `difficulty.energy_difficulty` — the
header's *self-declared* target — at `:673`. This is exactly the inversion
`HasValidProofOfWork-vs-ContextualCheckBlockHeader.md` forbids: *"`header.nBits`
and `header.nMajorWorkCtxSize` are peer-supplied claims. Neither is an
authority."*

It is not currently exploitable, because `:4249` and `:4252` prove
`header.nBits == expected_bits` and `header.nMajorWorkCtxSize ==
GetNextCtamMajor(...)` *before* `:4257` calls into CTAM. The safety is entirely
positional: nothing in `VerifyHeader` states, asserts, or documents the
precondition, and any reuse of that entry point outside `ContextualCheckBlockHeader`
silently becomes self-referential.

---

## 2. Target shape

Three layers, each with one job.

```cpp
// Layer 1 — pure numeric energy check. Unchanged.
bool CheckProofOfWorkImpl(uint256 work_hash, unsigned int expected_nBits,
                          const Consensus::Params&);

// Layer 2 — NEW. Binds the full work tuple to the trusted period requirement,
// then defers to layer 1. No chain access, no lock, no daemon.
bool CheckHeaderProofOfWork(const CBlockHeader& header,
                            const WorkRequirements& expected,
                            const uint256& work_hash,
                            const Consensus::Params&);

// Layer 3 — adapter. CTAM digest bytes -> uint256 -> layer 1.
bool DigestMeetsTarget(const std::array<unsigned char, 32>& digest,
                       unsigned int expected_nBits);
```

`WorkRequirements` is the tuple already specified in the companion note
(`nBits`, `nMajorWorkCtxSize`, `nMinorWorkRounds`), computed **once** by the
caller and passed in as trusted state.

### 2.1 Why the memory check is not a second half of `CheckProofOfWorkImpl`

The proposal to split `CheckProofOfWorkImpl` into an energy check plus a memory
check should be implemented as layer 2 above, not inside layer 1. Three reasons:

1. **Different shapes.** Energy is an *inequality* against a target; memory is an
   *equality* against a schedule value. They also produce different rejection
   codes — `high-hash` versus `bad-ctam-major` — and merging them would collapse
   two distinguishable peer-scoring outcomes into one boolean.
2. **Different inputs — not different locking.** The *comparison*
   `header.nMajorWorkCtxSize == expected.nMajorWorkCtxSize` is pure equality. It
   needs no chain access and no lock, exactly like the target comparison. What is
   not pure is *deriving* `expected`: `GetNextCtamMajor(pindexPrev, params)`
   ([`src/pow.cpp:107`](../../../../../src/pow.cpp)) requires a resolved
   `const CBlockIndex*`, consults `GetDualPowAdjustment` and
   `pindexPrev->GetAncestor(first_height)->GetBlockTime()`, and would re-run that
   retarget-window walk for every header. `CheckProofOfWorkImpl` today takes only
   values; handing it a `pindexPrev` makes the numeric primitive uncallable
   without a built block index and recomputes per header what is fixed per period.
   That is what the companion note rules out — *"It should not call
   `GetNextWorkRequired()` or `GetNextCtamMajor()` and should not build synthetic
   block indexes"*: establish the tuple once, then compare against it.

   For the record, since it is easy to assume otherwise: **none of this is a
   locking constraint.** `GetNextCtamMajor` and `GetNextWorkRequired` carry no
   `EXCLUSIVE_LOCKS_REQUIRED` annotation, and the `CBlockIndex` fields they read —
   `nHeight`, `nTime`, `nMajorWorkCtxSize`, `pprev`, `pskip` — are not
   `GUARDED_BY(cs_main)`. Only `nFile`, `nDataPos`, `nUndoPos`, and `nStatus` are
   ([`src/chain.h:156-184`](../../../../../src/chain.h)). The "ancestry resolution
   needs `cs_main`" rule in §4 of [`doc/bng/consensus-rules.md`](../../../consensus-rules.md)
   is about resolving a hash through `m_block_index`, not about walking an
   already-resolved pointer.
3. **There is no memory work quantity.** Chainwork ignores the memory dial by
   design, asserted by `chainwork_ignores_ctam_memory_difficulty`
   ([`src/test/pow_tests.cpp:176`](../../../../../src/test/pow_tests.cpp)). So
   there is nothing for a memory comparator to compare *against* — only a
   scheduled value to match.

The memory dimension enters the proof as an **input** (CTAM must run at the
expected context size), and as an **equality check** on the header field. Both
belong in layer 2.

---

## 3. Byte-order bug: BNG and CTAM both diverge from Bitcoin Core

**Decision (accepted): Bitcoin Core's convention is normative. Both BNG and the
CTAM daemon are wrong today and both change. This is a bug fix, not a
compatibility shim — released as CTAM `0.5.1`, shipped in lockstep with the BNG
side.**

`CompactTargetFromBits` builds the target most-significant-byte-first. For
`nBits = 0x1d00ffff`: `exponent = 29`, `mantissa = 0x00ffff`, `start = 3`, giving

```text
target = [00 00 00 | 00 ff ff | 00 ... 00]
          ^ index 0 is the MOST significant byte
```

and `digest <= target` on `std::array` compares index 0 first — so the CTAM path
reads the digest **big-endian**. The daemon uses the same convention
(`compact_target_from_energy_difficulty` and `hash_meets_target`,
`ctam:src/server/rest/crypto.rs:185` and `:228`), so miner and verifier agree
with each other today.

Core does the opposite. `UintToArith256` treats `uint256` byte 0 as the **least**
significant — the standard Bitcoin convention where a hash byte string is read
little-endian and `ToString()` reverses for display.

### 3.1 The fix, both sides

**Canonical rule, after this change:** a CTA-SHA256 digest is interpreted as a
**little-endian** 256-bit integer, byte 0 least significant — identical to how
Core reads a SHA256d block hash.

**BNG side.** Layer 3 becomes the direct construction, with *no* reversal, which
is what makes the digest read little-endian through `UintToArith256`:

```cpp
bool DigestMeetsTarget(const std::array<unsigned char, 32>& digest, unsigned int bits)
{
    return CheckProofOfWorkImpl(uint256{digest}, bits, params);
}
```

`CompactTargetFromBits` ([`src/node/ctam_miner.cpp:41`](../../../../../src/node/ctam_miner.cpp))
is then dead and should be deleted rather than left as a second implementation.

**Staging note.** That final form needs a `Consensus::Params&`, which
`DigestMeetsTarget` does not currently take and `CtamMiningBackend` does not hold
— its constructor takes only `ArgsManager&`. Plumbing it also switches on
`powLimit` enforcement (§4 item 1), which is a second behavior change. Phase 1
therefore fixes **byte order only**, keeping the existing signature:

```cpp
arith_uint256 target;
bool negative, overflow;
target.SetCompact(bits, &negative, &overflow);
if (negative || overflow || target == 0) return false;
return UintToArith256(uint256{digest}) <= target;   // UintToArith256 == little-endian
```

Phase 2 replaces this body with the `CheckProofOfWorkImpl` call once
`WorkRequirements` and the params plumbing land, and decides `powLimit`
deliberately rather than as a side effect.

**CTAM side.** `compact_target_from_energy_difficulty` may keep building the
target most-significant-byte-first; the comparator changes to read the digest
little-endian:

```rust
pub(super) fn hash_meets_target(hash: &[u8; 32], target: &[u8; 32]) -> bool {
    // Bitcoin Core reads a proof-of-work digest as a little-endian integer.
    hash.iter().rev().cmp(target.iter()) != Ordering::Greater
}
```

This is the daemon's mining stop condition, so `POST /mining` and the legacy
`POST /crypto/mine_csha256` both change with it — correctly, since the whole
point is that the miner and the verifier must agree.

### 3.2 Consequences to plan for

- **Lockstep upgrade, no negotiation.** A `0.5.0` daemon paired with a fixed node
  (or the reverse) mines digests the other rejects, and the chain stalls
  immediately. There is no version handshake covering this rule; the release must
  be treated as coupled.
- **The acceptance set changes, so previously mined blocks do not survive.** Any
  chain mined under the old rule — regtest caches under `build_all_test/test/cache`,
  hard-coded block hashes in the functional suite — must be regenerated. This
  overlaps `broken_tests.md`; expect another round of hash churn there.
- **Check genesis explicitly.** `CheckCtamProofOfWork` requires a `pindexPrev`
  ([`src/validation.cpp:107`](../../../../../src/validation.cpp)), so genesis is
  not CTAM-verified on the normal path — but confirm no other path re-checks it
  before assuming the configured genesis nonce still stands.

**Invariant to test forever after:** BNG's verification acceptance rule and the
daemon's mining stop condition accept exactly the same digests. Any change to one
is a change to both.

---

## 4. Secondary behavior changes to decide deliberately

Each of these follows from routing the CTAM path through `pow.cpp`, and each is
observable:

1. **`powLimit` becomes enforced on the CTAM path.** `DeriveTarget` rejects
   targets above `params.powLimit`; `CompactTargetFromBits` never did. Likely
   desirable as defence in depth, but it interacts with `-ctamtestdiffbits`
   ([`src/validation.cpp:98`](../../../../../src/validation.cpp)), which can set a
   target the equality check at `:4249` would otherwise let through.
2. **Malformed `nBits` stops throwing.** Today it raises out of
   `VerifyHeaderOnce`; after unification it returns `false` → `INVALID_HEADER` →
   `high-hash` → `Misbehaving`. That converts a local error into peer punishment.
   Unreachable in practice while `:4249` runs first, but it is a real change to
   the failure path.
3. **The fuzz-determinism hook.** `CheckProofOfWork` short-circuits under
   `EnableFuzzDeterminism()` ([`src/pow.cpp:245`](../../../../../src/pow.cpp)).
   Layer 3 must choose deliberately whether the CTAM path inherits that bypass;
   calling `CheckProofOfWorkImpl` directly avoids it.

---

## 5. Test requirements

Beyond updating existing `pow_tests` and `ctam_miner_tests`:

- **Byte-order regression, on both sides.** Fix a digest/`nBits` pair that
  satisfies the target little-endian but not big-endian, plus its converse. BNG's
  `DigestMeetsTarget`, `CheckProofOfWorkImpl`, and the daemon's
  `hash_meets_target` must agree on both vectors, and the little-endian reading
  must be the accepting one. This is the test that would have caught §3; it must
  not be skipped for looking tautological.

  The vectors, fixed by the CTAM `0.5.1` side and to be reused verbatim in
  `src/test/bng/ctam_miner_tests.cpp` and
  `test/functional/test_framework/ctam_block_solver.py`. All four use `nBits =
  0x1d00ffff`; digest bytes are written **index 0 first**, i.e. as the daemon
  returns `digest_hex`:

  ```text
  target (expanded, most significant byte first):
    00000000ffff0000000000000000000000000000000000000000000000000000

  ff00000000000000000000000000000000000000000000000000000100000000
    little-endian: ACCEPT      big-endian: reject
  00000000010000000000000000000000000000000000000000000000000000ff
    little-endian: REJECT      big-endian: accept
  0000000000000000000000000000000000000000000000000000ffff00000000
    little-endian: ACCEPT (exactly equal to the target)
  0100000000000000000000000000000000000000000000000000ffff00000000
    little-endian: REJECT (target + 1)
  ```

  The first two are the discriminating pair — they are byte-reverses of each
  other, so an implementation that gets both right is necessarily reading the
  digest little-endian. The last two pin the `<=` boundary. The daemon's copy
  lives in the test module beside `hash_meets_target`
  (`ctam:src/server/rest/crypto.rs`).
- **Both dimensions, independently.** A header with correct `nBits` and wrong
  `nMajorWorkCtxSize` must fail with `bad-ctam-major`, not `high-hash`, and vice
  versa.
- **Claimed vs expected.** A header claiming an easier `nBits` than the schedule
  requires must be rejected even if its digest satisfies the *claimed* target —
  the case that is currently caught only by statement ordering.
- **`powLimit` boundary**, including the `-ctamtestdiffbits` path.
- **Minor-rounds equality**, which today is validated only inside
  `ValidateDifficultyTriple` ([`src/crypto/ctam_sha256.cpp:23`](../../../../../src/crypto/ctam_sha256.cpp)).

---

## 6. Scope: what this does and does not close

**Resolves**, in `broken_design.md` §3 and the claimed-vs-expected inversion:

- one comparator instead of two, with one `powLimit` rule and one byte order;
- the memory dimension bound at the proof site rather than three statements away;
- the proof check consuming trusted `WorkRequirements` instead of header claims,
  removing the positional-safety dependency;
- `HasValidProofOfWork`'s misleading zero-digest call. It now binds eligible
  batches to a trusted active-period tuple; enumerated cannot-prefilter cases
  retain only compact-target well-formedness, with no digest-check pretense.

**Does not resolve** the substance of `broken_design.md` §3. That section's real
content is that BNG removed the work check from *three* cheap header gates,
because none of them can compute a CTA-SHA256 digest without a parent lineage and
a daemon round-trip:

| Gate | Core | BNG today |
|---|---|---|
| `HasValidProofOfWork` | rejects on real work | trusted tuple equality plus target sanity for eligible active-period batches; target sanity only for the enumerated exceptions ([`src/validation.cpp:4173`](../../../../../src/validation.cpp)) |
| `ValidateAndProcessSingleHeader` (presync) | `CheckProofOfWork` | no work check ([`src/headerssync.cpp:178`](../../../../../src/headerssync.cpp)) |
| `ValidateAndStoreRedownloadedHeader` | `CheckProofOfWork` | no work check |

Meanwhile `CalculateClaimedHeadersWork`, `GetAntiDoSWorkThreshold`,
`nMinimumChainWork`, and the headerssync commitment scheme all still reason about
**claimed** work. The tuple prefilter prevents a peer from inventing an easier or
harder requirement in its header, but fabricating a header that claims the
correct tuple is still free until CTAM replay checks its digest. Unifying the
comparators does not make that replay free or in-process.

That gap needs its own note. This one should not be cited as closing it.

### 6.1 The work requirement is branch-period-constant — a tuple prefilter is reachable

The §6 table says a pre-parent proof gate is impossible because the CTA-SHA256
digest needs a parent lineage. That remains true for the **digest**. The
**expected tuple** has a weaker dependency: after a branch has crossed a retarget
boundary, the resulting tuple is normally copied unchanged by every descendant
until the next boundary.

| Member | Source | When it can change |
|---|---|---|
| `nBits` | [`GetNextWorkRequired`](../../../../../src/pow.cpp) | at an ENERGY retarget boundary; also per block under the min-difficulty rule during an ENERGY week |
| `nMajorWorkCtxSize` | `GetNextCtamMajor` | at a MEMORY retarget boundary when retargeting is enabled |
| `nMinorWorkRounds` | `BNG_MINOR_WORK_ROUNDS_FIXED` | never — fixed by consensus |

The precise invariant is therefore **branch-period constancy**, not global
height constancy. The transition value is computed from the boundary branch's
own state: its previous tuple, retarget-window timestamps, and parent MTP. Two
forks can occupy the same numbered period and still carry different tuples if
they entered it through different boundary blocks. Once two candidates are
known to descend from the same period-boundary block, their immediate parents
are irrelevant to the tuple for the rest of that period.

This also corrects the old “week-boundary siblings” wording. Literal siblings
share one parent and therefore one parent MTP. The real risk is two competing
branch parents at a retarget boundary: their MTP values may select different
ENERGY/MEMORY dials. Even when they select the same dial, their retarget-window
timestamps may produce different new values.

#### Conditions for the active-tip tuple prefilter

`ProcessHeadersMessage` can safely reuse `ActiveChain().Tip()`'s tuple only when
all of the following are established:

1. The first header's parent is in the block index, so the candidate heights are
   known. In particular, this excludes a later PRESYNC message whose parent is
   retained only inside `HeadersSyncState`.
2. The whole continuous batch lies strictly after the active period's boundary
   and before its next boundary.
3. The first parent and active tip have the **same block-index ancestor at the
   period-start height**. This proves that the tuple was produced by the same
   transition state while still allowing forks later in the period.
4. No per-block min-difficulty exception applies. The current helper
   conservatively declines all `fPowAllowMinDifficultyBlocks` networks, even
   though a provable MEMORY week could be optimized later.

Those checks are implemented by `GetBranchPeriodWorkRequirementsForHeaderBatch` and
are performed during the same brief `cs_main` acquisition that resolves the
first parent. The tuple itself is copied before releasing the lock. A later
active-tip movement does not invalidate it: it remains the trusted tuple for the
already-resolved shared-boundary ancestry.

#### Cannot-prefilter cases and their safe verdict

| Case | Why the active-tip tuple is not authoritative | Current action |
|---|---|---|
| Candidate is the retarget-boundary header | its tuple must be calculated from the preceding period | compact-target sanity only; contextual derivation later |
| Batch crosses into the next period | one tuple cannot describe the whole batch | compact-target sanity only |
| Candidate belongs to an earlier period | the active tip carries a later period's tuple | compact-target sanity only |
| Same height range but a different period-boundary ancestor | that branch may have computed different energy or memory difficulty | compact-target sanity only |
| First parent is unknown to the block index | boundary ancestry and CTAM lineage are unavailable, even if headerssync separately tracks a nominal height | do not punish for tuple/digest uncertainty; retain compact-target sanity and then use the existing headerssync or unconnecting-header path |
| Min-difficulty network | `nBits` may depend on each candidate timestamp and the last non-special block | compact-target sanity only |

`PermittedDifficultyTransition` is only a coarse headerssync bound. It constrains
`nBits` to equality between retargets and a factor-of-four range at a retarget;
it does not derive the exact `nBits`, validate `nMajorWorkCtxSize`, or prove a
CTA-SHA256 digest, and it returns `true` unconditionally on min-difficulty
networks. It must not be described as resolving the cases above.

#### What the prefilter proves

The implemented early gate is the header-only overload of
`CheckHeaderProofOfWork`: it binds `nBits`, `nMajorWorkCtxSize`, and
`nMinorWorkRounds` to the trusted tuple and rejects an unusable compact target.
For an eligible batch it prevents headerssync from accepting an invented
difficulty claim, but it is **not yet a genuine proof-of-work check**. A peer can
still fabricate a header carrying the correct tuple for free.

Coverage is also message-local. The first low-work PRESYNC message can connect
to `m_block_index` and use the active-period tuple, while the next message often
connects only to `HeadersSyncState::m_last_header_received`. The block-index
lookup then fails and `ProcessHeadersMessage` takes the conservative fallback.
Inside PRESYNC, `PermittedDifficultyTransition` checks only coarse `nBits` and
chainwork remains calculated from the claim; it does not bind
`nMajorWorkCtxSize` or `nMinorWorkRounds`. Carrying a trusted branch-period
cursor through `HeadersSyncState` is a separate remaining improvement.

CTA-SHA256 replay remains later in `ContextualCheckBlockHeader`. There the
daemon-produced digest is passed to the complete `CheckHeaderProofOfWork`
overload. If that replay is ever moved into the early gate, its result must stay
tri-state: `BRANCH_STATE_MISMATCH` for an unavailable lineage means *cannot
tell*, not *invalid*. Calling `Misbehaving()` on that result could punish an
honest peer for announcing an unknown fork. The round-trip cost and retained
branch/generation-lock interaction must also be measured before such a move.

---

## 7. Work items

**This file is the single tracking home for the PoW-unification activity.**
Record progress here rather than in `broken_design.md`, `TODO`, or a new note;
those should link here instead of restating status.

### Phase 1 — byte-order fix (CTAM `0.5.1`, coupled release)

- [x] CTAM: `hash_meets_target` reads the digest little-endian
      (`ctam:src/server/rest/crypto.rs:228`), with unit vectors from §5.
      Done on branch `fix/byte-order`; `compact_target_from_energy_difficulty` still expands
      the target most-significant-byte-first, only the digest's reading moved
- [x] CTAM: bump `Cargo.toml` `0.5.0` → `0.5.1`, note the coupling in its changelog
- [x] BNG: `DigestMeetsTarget` reads the digest little-endian and
      `CompactTargetFromBits` is deleted
      ([`src/node/ctam_miner.cpp:41-70`](../../../../../src/node/ctam_miner.cpp)).
      **Phase 1 does not plumb `Consensus::Params`** — see the staging note in
      §3.1; full delegation to `CheckProofOfWorkImpl` lands in Phase 2
- [x] BNG: the functional test framework has a **third** copy of the comparator —
      `_compact_target` plus the `int(digest_hex, 16) > target` test in
      [`test/functional/test_framework/ctam_block_solver.py:355-393`](../../../../../test/functional/test_framework/ctam_block_solver.py).
      It must move to the same convention or the invalid-PoW helpers will build
      headers the node considers valid
- [x] Verify `POST /mining` and `POST /crypto/mine_csha256` both pick up the new
      comparator (shared helper, but assert it). Asserted end-to-end in
      `ctam:tests/rest_mining.rs` and `ctam:tests/rest_crypto_mine_csha256.rs`: at
      `energy_difficulty = 0x2000ffff` the two byte orders stop on different nonces (123 vs 29)
      over the same range, so each endpoint's winning nonce pins the rule it applied.
      `ctam:tests/test_ctam_mining_flows_e2e.py` held a **fourth** copy of the comparator
      (`_digest_meets_target`, client-side mining loop over `POST /crypto/cta_sha256`) and was
      moved to the same convention
- [ ] Regenerate regtest caches and hard-coded functional-test hashes; fold the
      churn into `broken_tests.md`
- [ ] Confirm no path re-checks genesis proof-of-work before trusting the
      configured genesis nonce (§3.2)

### Phase 2 — layering (§2)

- [x] Introduce `WorkRequirements`. It is derived once at the contextual
      validation site and once per eligible P2P batch; no dedicated cache was
      added
- [x] Add `CheckHeaderProofOfWork` (layer 2) binding `nBits`,
      `nMajorWorkCtxSize`, `nMinorWorkRounds` by equality. The header-only
      overload is the P2P tuple prefilter; the digest overload completes the
      proof after CTA-SHA256 replay
- [x] `VerifyHeader` consumes trusted `expected` instead of
      `BuildCtamDifficulty(header)` ([`src/node/ctam_miner.cpp:443`](../../../../../src/node/ctam_miner.cpp))
- [x] `HasValidProofOfWork` receives the active-tip period requirement and
      calls the header-only `CheckHeaderProofOfWork`; enumerated cannot-prefilter
      cases retain compact-target well-formedness only. The zero-digest call is
      gone ([`src/validation.cpp:4173`](../../../../../src/validation.cpp))
- [x] Decide the three items in §4: the complete path enforces `powLimit`,
      malformed `nBits` is a false verdict at the header gate, and the final
      digest comparison deliberately retains `CheckProofOfWork`'s fuzz hook

### Phase 3 — tests and documentation

- [ ] Implement the §5 test set
- [ ] Update `broken_design.md` §3 to point here for the resolved parts, and to
      state plainly that the three-gate DoS question remains open (§6)
- [ ] Revisit [`doc/bng/consensus-rules.md`](../../../consensus-rules.md) §1/§1.1
      if the proof formula's operands change
- [ ] Open a separate note for the three-gate anti-DoS gap (§6) — it is not part
      of this activity. It must start from §6.1, not from the §6 table: the
      branch-period-constant property makes a tip-derived `expected` viable only
      after proving shared boundary ancestry, so the note's subject is the
      cannot-tell verdict problem and the split-the-batch design, not a blanket
      claim that `expected` is unknowable or globally height-derived
- [x] Hoist `LookupBlockIndex(headers[0].hashPrevBlock)` above
      `CheckHeadersPoW`; when a connecting batch is wholly inside the active
      tip's period and shares its boundary ancestor, derive `expected` once and
      run the header-only `CheckHeaderProofOfWork` before headerssync consumes
      claimed chainwork. Retarget, earlier-period, differing-boundary, and
      min-difficulty cases retain the conservative compact-target check
- [ ] Measure whether the real CTAM replay should also move into the early gate.
      It currently remains in `ContextualCheckBlockHeader`, after the pure tuple
      prefilter. Do not assume that up to 2000 daemon round-trips are prohibitive;
      that claim has not been benchmarked
- [ ] Extend the tuple gate across multi-message PRESYNC. A continuation's first
      parent is normally held only by `HeadersSyncState`, so the current
      block-index eligibility test falls back after the initial connecting
      message. Any cursor must segment at retarget boundaries and preserve the
      cannot-tell behavior for min-difficulty and unresolved branch state
