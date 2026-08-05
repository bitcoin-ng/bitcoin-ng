# 04 — BNG block header v2

**Normative.** Defines the header layout, the `nHeight` field's semantics, and the rules that may
and may not read it.

The rewind-window change that shipped alongside this one is architecture, not format, and lives in
[`../architecture/10-trunk-and-branches.md`](../architecture/10-trunk-and-branches.md).

---

## 1. Layout

```text
offset  size  field                 type
     0     4  nVersion              int32_t
     4    32  hashPrevBlock         uint256
    36    32  hashMerkleRoot        uint256
    68    32  hashHistoryMMRRoot    uint256
   100     4  nTime                 uint32_t
   104     4  nBits                 uint32_t
   108     2  nMajorWorkCtxSize     uint16_t
   110     1  nMinorWorkRounds      uint8_t
   111     4  nHeight               uint32_t
   115     4  nNonce                uint32_t
   ---   119  total
```

```c++
static constexpr size_t BNG_HEADER_V2_SIZE = 119;
static constexpr size_t BNG_HEADER_V2_NONCE_OFFSET = 115;
```

All fields little-endian.

**Why `nHeight` sits where it does.** After the work fields and before `nNonce`, so the nonce stays
the trailing four bytes. CTAM mining mutates a 4-byte window at `nonce_offset`; keeping that window
trailing means the daemon side changes by exactly one number it is already given on every request.
Grouping `nHeight` next to `hashPrevBlock` — the two "position in the chain" fields — was considered
and rejected: it shifts six offsets and buys nothing.

`BNG_HEADER_V1_SIZE` / `BNG_HEADER_V1_NONCE_OFFSET` were **replaced**, not kept alongside. There is
no v1 chain to read, so there is no dual-parse path and no activation bit.

## 2. `nHeight` semantics

For a block `B` at height `H(B)`:

```text
B.nHeight == H(B)
```

Genesis is `0`. That is the entire encoding — no epoch, no wrap handling, no decode step.
`uint32_t` covers ~81,700 years at a 10-minute target.

**Naming.** The C++ member is `nHeight`, matching `CBlockIndex::nHeight`, which holds the identical
quantity — so `block.nHeight == pindexPrev->nHeight + 1` reads as what it is. The RPC and
Python-framework name is `height`. The wire type is `uint32_t` while `CBlockIndex::nHeight` remains
`int`, as in Core; the two meet only through the equality check in §3, which casts explicitly.

### 2.1 Why 32 bits

Decided; recorded so it is not relitigated.

| width | header size | wrap period |
|---|---|---|
| `uint16` | 117 | 65,536 blocks ≈ 1.25 years |
| `uint24` | 118 | 16,777,216 blocks ≈ 319 years |
| `uint32` | **119** | 4,294,967,296 blocks ≈ **81,700 years** |

A 16-bit wrapping field would have saved 2 bytes per header — 3.5% of header bandwidth instead of
1.7% — at the cost of a height-epoch counter, a nearest-wrap decode with a ±32,768-block validity
window, an "advisory only" fence around every consumer, and a class of tests writable only against
synthetic chains because mining a real wrap is infeasible. `uint24` removes the wrap for one byte
instead of two but needs a hand-rolled serialiser.

Four bytes buys a field with **no encoding at all**. That is the whole justification.

### 2.2 What the field is *not*

**It is a claim, not a proof.** A peer can put any value in it.

- Height for **consensus** always comes from the connected parent (`pindexPrev->nHeight + 1`). The
  header field is checked *against* that, never used *instead* of it.
- The work requirement is derived from the parent, so a low claimed height cannot buy a lower
  difficulty. It can only buy a rejection.
- For an unconnected header the claim is unverifiable and stays unverifiable until it connects.

Widening the field to 32 bits removed the *decode* ambiguity, not the *trust* question. Only the
first is gone.

#### Doesn't the proof-of-work round-trip bind the field?

It binds it, but not where the field is used, and the asymmetry is why §5 exists in the shape it
does. `nHeight` is inside the hashed payload, so a lying header cannot be produced by relabelling a
valid block — that changes the digest, which then almost certainly misses the target. A peer that
wants us to **accept** a false height must re-mine at the lie, at full cost.

But the round-trip is unavailable in exactly the case where the claim is useful:

- **Connected header** — verification has the parent, and so does §3, which settles the height
  deterministically and for free *before* any daemon call. The round-trip tells us nothing about
  height the parent had not already told us.
- **Unconnected header** — there is no parent state to verify against, so no round-trip runs at all
  and the answer is *cannot tell*. The attacker pays nothing to mis-state the height here, because
  nothing is checking it yet.

So proof-of-work binds the field for **acceptance**, never for the **unverified read** — and the
unverified read happens precisely where proof-of-work is uncheckable. That is why a prefilter
failure on a claim-selected tuple must never call `Misbehaving()`
([`07-p2p-headers.md`](07-p2p-headers.md)).

### 2.3 Relationship to BIP34

BIP34 already puts the absolute height in the coinbase scriptSig, enforced as `bad-cb-height`. That
is a *block* commitment: it needs the full block, so it is useless during headers sync, which is
exactly where a header-visible height is wanted. The two coexist and must agree (§4).

## 3. Consensus rule: `bad-height`

In `ContextualCheckBlockHeader`, alongside the `bad-diffbits` and `bad-ctam-major` equality checks
and using the same "trusted value, then equality" shape:

```c++
if (block.nHeight != static_cast<uint32_t>(nHeight)) {
    return state.Invalid(BlockValidationResult::BLOCK_INVALID_HEADER,
                         "bad-height", "incorrect block height in header");
}
```

`nHeight` here is `pindexPrev->nHeight + 1`, non-negative for every index entry, so the cast is
total.

**Placement is about determinism, not cost.** It sits with the other pure equality checks, before
the CTAM round-trip, because it needs nothing but the parent index and always gives the same answer.
**No claim is made that the round-trip is expensive** — verification runs on a branch, and creating
and rewinding a branch is cheap. Nothing in this specification is designed around avoiding
round-trips.

`CheckBlockHeader` does **not** check this field: like the rest of BNG's work checks it is
state-sensitive, and with no parent there is nothing to compare against.

## 4. BIP34 cross-check

Where BIP34 is enforced, additionally require `coinbase_height == block.nHeight`. This is redundant
with §3 for any block reaching `ContextualCheckBlock`, and reads only data already parsed. It reuses
`bad-cb-height` rather than minting a reject reason for a state §3 already excludes.

## 5. What may never trust the claimed height

Out of bounds for `header.nHeight` on any header that is not yet connected:

- any `state.Invalid(...)` decision;
- chainwork accounting and chain selection;
- CTAM commit or rewind preconditions on the trunk — those take the *connected* height;
- BIP9/versionbits, checkpoint and assumeutxo comparisons;
- **the size of any allocation, reservation, or loop bound.** A peer may claim `UINT32_MAX`. No code
  path may turn a claimed height, or a difference of two claimed heights, into a count of things to
  allocate.

In bounds: prefilter tuple selection ([`07-p2p-headers.md`](07-p2p-headers.md)), presync progress
logging, DoS bookkeeping, and debug output.

All period arithmetic on a claimed height is done in `int64_t`, because the claim is
attacker-chosen across the full `uint32_t` range.

## 6. Intra-batch consecutiveness

`CheckHeadersAreContinuous` requires, in addition to the hash linkage:

```text
headers[i].nHeight == headers[i-1].nHeight + 1
```

evaluated in **64-bit**, so a first header claiming `UINT32_MAX` cannot wrap into its successor's
comparison.

A batch violating this contradicts itself whatever it connects to, so `Misbehaving()` on it is
sound — the same class of judgement the existing hash-link requirement already makes. This is the
one claimed-height check that *may* punish.

## 7. Compatibility

A hard fork of the header format: old and new headers are not mutually parseable and every block
hash changes. BNG has no live network, so this is a clean break — no `nVersion` bit, no deployment,
no dual-parse path.

Consequences, all mechanical:

- every network's genesis re-mined, `chainparams.cpp` hashes updated;
- regtest assumeutxo height-110 `blockhash` updated. The UTXO set is content-identical, so
  `hash_serialized` and `m_chain_tx_count` do not move — only the block naming it;
- all CTAM-mined test chains, cached functional datadirs and persisted CTAM state directories
  invalidated.

`CBlockIndex` needed no new member (it already has `nHeight`) and `CDiskBlockIndex` no new
serialized field (it already persists that height); both header-reconstruction paths fill the field
from it. `CompressedHeader` carries it too.

The recurring failure pattern this produces in the test suites is written up once, in
[`../tests/header-change-playbook-aka-broken-tests.md`](../tests/header-change-playbook-aka-broken-tests.md).

## 8. Not in scope

- No activation logic, version bit or dual-parse compatibility path.
- **No change to chainwork.** Height contributes nothing to chain selection.
- **No change to the branch-period constancy argument.** The field narrows *which* trusted tuple to
  test a batch against; it does not make the tuple derivable from height. Two forks in the same
  numbered period can hold different tuples if they crossed the boundary through different blocks
  ([`01-retarget-schedule.md`](01-retarget-schedule.md) §6).
- No consensus maximum for height. `uint32_t` exceeds any reachable height; the attacker-chosen
  range is handled by §5, not by a bound.
