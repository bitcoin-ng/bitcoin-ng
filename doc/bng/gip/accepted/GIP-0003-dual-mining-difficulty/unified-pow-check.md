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
- `HasValidProofOfWork`'s misleading zero-digest call, which can then become an
  explicit compact-target well-formedness check with no PoW pretense.

**Does not resolve** the substance of `broken_design.md` §3. That section's real
content is that BNG removed the work check from *three* cheap header gates,
because none of them can compute a CTA-SHA256 digest without a parent lineage and
a daemon round-trip:

| Gate | Core | BNG today |
|---|---|---|
| `HasValidProofOfWork` | rejects on real work | `nBits` well-formedness only ([`src/validation.cpp:4173`](../../../../../src/validation.cpp)) |
| `ValidateAndProcessSingleHeader` (presync) | `CheckProofOfWork` | no work check ([`src/headerssync.cpp:178`](../../../../../src/headerssync.cpp)) |
| `ValidateAndStoreRedownloadedHeader` | `CheckProofOfWork` | no work check |

Meanwhile `CalculateClaimedHeadersWork`, `GetAntiDoSWorkThreshold`,
`nMinimumChainWork`, and the headerssync commitment scheme all still reason about
**claimed** work, which is free to fabricate once no gate verifies it. Unifying
the comparators does not restore a pre-parent gate — no arrangement of `pow.cpp`
can, because the digest is not computable without the daemon.

That gap needs its own note. This one should not be cited as closing it.

---

## 7. Work items

**This file is the single tracking home for the PoW-unification activity.**
Record progress here rather than in `broken_design.md`, `TODO`, or a new note;
those should link here instead of restating status.

### Phase 1 — byte-order fix (CTAM `0.5.1`, coupled release)

- [ ] CTAM: `hash_meets_target` reads the digest little-endian
      (`ctam:src/server/rest/crypto.rs:228`), with unit vectors from §5
- [ ] CTAM: bump `Cargo.toml` `0.5.0` → `0.5.1`, note the coupling in its changelog
- [ ] BNG: `DigestMeetsTarget` reads the digest little-endian and
      `CompactTargetFromBits` is deleted
      ([`src/node/ctam_miner.cpp:41-70`](../../../../../src/node/ctam_miner.cpp)).
      **Phase 1 does not plumb `Consensus::Params`** — see the staging note in
      §3.1; full delegation to `CheckProofOfWorkImpl` lands in Phase 2
- [ ] BNG: the functional test framework has a **third** copy of the comparator —
      `_compact_target` plus the `int(digest_hex, 16) > target` test in
      [`test/functional/test_framework/ctam_block_solver.py:355-393`](../../../../../test/functional/test_framework/ctam_block_solver.py).
      It must move to the same convention or the invalid-PoW helpers will build
      headers the node considers valid
- [ ] Verify `POST /mining` and `POST /crypto/mine_csha256` both pick up the new
      comparator (shared helper, but assert it)
- [ ] Regenerate regtest caches and hard-coded functional-test hashes; fold the
      churn into `broken_tests.md`
- [ ] Confirm no path re-checks genesis proof-of-work before trusting the
      configured genesis nonce (§3.2)

### Phase 2 — layering (§2)

- [ ] Introduce `WorkRequirements` and decide where the per-period tuple is
      cached (`CBlockIndex`, a `DifficultyState`, or a validation cursor)
- [ ] Add `CheckHeaderProofOfWork` (layer 2) binding `nBits`,
      `nMajorWorkCtxSize`, `nMinorWorkRounds` by equality
- [ ] `VerifyHeader` consumes trusted `expected` instead of
      `BuildCtamDifficulty(header)` ([`src/node/ctam_miner.cpp:443`](../../../../../src/node/ctam_miner.cpp))
- [ ] `HasValidProofOfWork` becomes an explicit compact-target well-formedness
      check; drop the zero-digest call
      ([`src/validation.cpp:4173`](../../../../../src/validation.cpp))
- [ ] Decide the three items in §4 (`powLimit` enforcement, malformed-`nBits`
      failure path, fuzz-determinism hook)

### Phase 3 — tests and documentation

- [ ] Implement the §5 test set
- [ ] Update `broken_design.md` §3 to point here for the resolved parts, and to
      state plainly that the three-gate DoS question remains open (§6)
- [ ] Revisit [`doc/bng/consensus-rules.md`](../../../consensus-rules.md) §1/§1.1
      if the proof formula's operands change
- [ ] Open a separate note for the three-gate anti-DoS gap (§6) — it is not part
      of this activity
