# 02 — Work requirements and the proof check

**Normative.** Defines the trusted work tuple, the layering of the proof check, and the digest byte
order.

Where the tuple comes from: [`01-retarget-schedule.md`](01-retarget-schedule.md). Where it is
enforced: [`06-header-validation.md`](06-header-validation.md). What a prefilter may conclude from
it: [`07-p2p-headers.md`](07-p2p-headers.md).

---

## 1. The rule

A consensus-facing proof check validates the complete, trusted work requirement for the branch's
current period **in one operation**:

```text
header.nBits             == expected.nBits
AND header.nMajorWorkCtxSize == expected.nMajorWorkCtxSize
AND header.nMinorWorkRounds  == expected.nMinorWorkRounds
AND computed_work_hash       <= target(expected.nBits)
```

and the digest itself must have been produced at the expected cost:

```text
computed_work_hash = CTA-SHA256(header,
                                expected.nMajorWorkCtxSize,
                                expected.nMinorWorkRounds,
                                parent's CTAM state)
```

> **`header.nBits` and `header.nMajorWorkCtxSize` are peer-supplied claims. Neither is an
> authority.** The target comparison uses `expected.nBits`; CTAM runs at
> `expected.nMajorWorkCtxSize`.

Before this rule, `VerifyHeaderOnce` built its CTAM difficulty from the header and then compared the
returned digest against the header's *self-declared* target. That was a self-referential proof. It
was not exploitable, because the equality checks happened to run three statements earlier — but the
safety was **entirely positional**: nothing stated the precondition, and any reuse of that entry
point outside `ContextualCheckBlockHeader` would have become self-referential silently.

## 2. `WorkRequirements`

```c++
struct WorkRequirements {
    uint32_t nBits;
    uint16_t nMajorWorkCtxSize;
    uint8_t  nMinorWorkRounds;
};
```

Produced by `GetNextWorkRequirements(pindexPrev, pblock, params)`
([`src/pow.h`](../../../../../src/pow.h), [`src/pow.cpp`](../../../../../src/pow.cpp)).
`nMinorWorkRounds` is carried even though it is a consensus constant, so the requirement is complete
in one place rather than checked in two.

It is derived **once** per validation site and per eligible P2P batch, then passed down as trusted
state. Deriving it needs a resolved `const CBlockIndex*` and a retarget-window walk; comparing
against it is pure equality.

## 3. Three layers

```c++
// Layer 1 — pure numeric energy check. Bitcoin Core's, unchanged.
bool CheckProofOfWorkImpl(uint256 work_hash, unsigned int expected_nBits,
                          const Consensus::Params&);

// Layer 2 — binds the full work tuple to the trusted period requirement,
// then defers to layer 1. No chain access, no lock, no daemon.
bool CheckHeaderProofOfWork(const CBlockHeader& header,
                            const WorkRequirements& expected,
                            const uint256& work_hash,
                            const Consensus::Params&);

// Layer 3 — adapter. CTAM digest bytes -> uint256 -> layer 1.
bool DigestMeetsTarget(const std::array<unsigned char, 32>& digest,
                       unsigned int expected_nBits);
```

Layer 2 has two overloads. The **header-only** one checks the three field equalities and that the
expected `nBits` derives a usable target — this is the P2P prefilter. The **complete** one does that
and then compares an externally computed digest against `target(expected.nBits)`.

### 3.1 Why the memory check is layer 2, not a second half of layer 1

1. **Different shapes.** Energy is an *inequality* against a target; memory is an *equality* against
   a schedule value. They produce different rejection codes — `high-hash` versus `bad-ctam-major` —
   and merging them would collapse two distinguishable peer-scoring outcomes into one boolean.
2. **Different inputs, not different locking.** Handing `pindexPrev` to the numeric primitive would
   make it uncallable without a built block index and would re-run a retarget-window walk per
   header, recomputing what is fixed per period.
   For the record, since it is easy to assume otherwise: **none of this is a locking constraint.**
   `GetNextCtamMajor` and `GetNextWorkRequired` carry no `EXCLUSIVE_LOCKS_REQUIRED`, and the
   `CBlockIndex` fields they read — `nHeight`, `nTime`, `nMajorWorkCtxSize`, `pprev`, `pskip` — are
   not `GUARDED_BY(cs_main)`. Only `nFile`, `nDataPos`, `nUndoPos` and `nStatus` are. The
   "ancestry resolution needs `cs_main`" rule concerns resolving a hash through `m_block_index`, not
   walking an already-resolved pointer.
3. **There is no memory work *quantity* to compare against.** Memory enters chain selection as a
   multiplier on the block's contribution ([`05-chainwork.md`](05-chainwork.md)), not as a second
   comparator. At the proof site there is only a scheduled value to match.

So the memory dimension enters the proof twice, in two different ways: as an **input** (CTAM runs at
that context size) and as an **equality check** on the header field. Both belong in layer 2.

## 4. Digest byte order

**Canonical rule: a CTA-SHA256 digest is a little-endian 256-bit integer, byte 0 least
significant** — identical to how Core reads a SHA256d block hash through `UintToArith256`.

This was a real bug on both sides, fixed in lockstep with CTAM `0.5.1`. The daemon and BNG had
independently adopted a big-endian lexicographic comparison, so miner and verifier agreed with each
other and nothing looked broken. The fix changes the accepted digest set, so it is a coupled release:
a `0.5.0` daemon paired with a fixed node mines digests the other rejects and the chain stalls
immediately. There is no version handshake covering this rule.

**Invariant to test forever after:** BNG's verification acceptance rule and the daemon's mining stop
condition accept exactly the same digests. Any change to one is a change to both.

## 5. Required test vectors

The four vectors below are fixed by CTAM `0.5.1` and must be reused **verbatim** on both sides —
`src/test/bng/ctam_miner_tests.cpp` and
[`test/functional/test_framework/ctam_block_solver.py`](../../../../../test/functional/test_framework/ctam_block_solver.py).
All use `nBits = 0x1d00ffff`; digest bytes are written **index 0 first**, as the daemon returns
`digest_hex`:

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

The first two are the discriminating pair: they are byte-reverses of each other, so an
implementation that gets both right is necessarily reading the digest little-endian. The last two
pin the `<=` boundary. **This test must not be skipped for looking tautological** — it is the one
that would have caught §4.

Also required:

- **Both dimensions, independently.** Correct `nBits` with wrong `nMajorWorkCtxSize` must fail with
  `bad-ctam-major`, not `high-hash`, and vice versa.
- **Claimed versus expected.** A header claiming an easier `nBits` than the schedule requires must
  be rejected *even if its digest satisfies the claimed target* — the case that used to be caught
  only by statement ordering.
- **`powLimit` boundary**, including the `-ctamtestdiffbits` path.
- **Minor-rounds equality.**

Tracked as [`../STATUS.md`](../STATUS.md) H-02.

## 6. Decided behaviours at the edges

Three consequences of routing the CTAM path through `pow.cpp`, each decided deliberately rather than
inherited:

| Behaviour | Decision |
|---|---|
| `powLimit` on the CTAM path | **Enforced** by the complete path. `DeriveTarget` rejects targets above `params.powLimit`; the old local comparator never did. Interacts with `-ctamtestdiffbits`, which is folded into the trusted tuple rather than living as a second accepted value |
| Malformed `nBits` | **A false verdict at the header gate**, not a thrown exception. Previously it raised out of `VerifyHeaderOnce` |
| The fuzz-determinism hook | The final digest comparison **deliberately retains** `CheckProofOfWork`'s short-circuit under `EnableFuzzDeterminism()` |

## 7. What this does *not* establish

Binding the tuple is not a work gate. A peer can still fabricate a header carrying the correct tuple
for free — the cost is in producing a digest that meets the target, and that check requires the
parent's CTAM state. [`07-p2p-headers.md`](07-p2p-headers.md) states exactly what the early gate
proves; [`../analysis/presync.md`](../analysis/presync.md) states what remains open.
