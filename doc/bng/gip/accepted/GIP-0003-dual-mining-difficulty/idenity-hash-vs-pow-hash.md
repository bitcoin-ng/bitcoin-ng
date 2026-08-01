# GIP-0003: Identity Hash vs. Proof-of-Work Hash

## Decision

BNG has two different hashes with different consensus responsibilities:

```text
identity hash != proof-of-work hash
```

They must remain separate in code, validation, P2P logic, diagnostics, and
tests. A function or variable must not use the generic word `hash` where the
distinction affects correctness.

## RISKS

### R1 — Bitcoin Core's identity/work invariant is gone (HIGH, OPEN)

Bitcoin Core's networking and validation code was written around:

```text
block identity hash == proof-of-work hash
```

BNG changed that invariant:

```text
CBlockHeader::GetHash() == SHA256d identity
proof-of-work hash      == stateful CTA-SHA256 digest
```

This is not merely a naming problem. Every inherited use of `GetHash()`, every
"PoW checked" flag, and every admission decision built around claimed chainwork
must be reviewed. The review is open; this document must not declare BIP152 or
another inherited path safe merely because the current call graph appears to
reach contextual validation eventually.

The design decision itself also needs review. Keeping a separate SHA256d block
identity may be correct, but that conclusion must follow from an audit of the
consensus and P2P consequences. Conversely, replacing `GetHash()` globally with
CTA-SHA256 would redefine parent links, inventory keys, compact-block IDs,
genesis hashes, and block-index keys, and cannot be done as a local fix.

### R2 — `CheckHeadersAreContinuous` establishes identity linkage only

The exact implementation is:

```cpp
uint256 hashLastBlock;
for (const CBlockHeader& header : headers) {
    if (!hashLastBlock.IsNull() && header.hashPrevBlock != hashLastBlock) {
        return false;
    }
    hashLastBlock = header.GetHash();
}
```

Therefore a `HEADERS` batch is chained as:

```text
header[1].hashPrevBlock == SHA256d(header[0])
header[2].hashPrevBlock == SHA256d(header[1])
...
```

That proves only that peer-supplied identities form a syntactically continuous
candidate sequence. It proves no CTA-SHA256 work. An attacker can construct the
entire identity chain without paying the advertised energy or memory cost.

An anchored first parent still gives the candidate sequence an unambiguous
order and derived heights. Those facts may drive difficulty calculation and
CTAM overlay positioning, but no header's work may be counted merely because
the identity links are continuous.

### R3 — BIP152 inherits the broken assumption (HIGH, OPEN)

Compact-block handling currently does all of the following:

1. defines `blockhash` as `cmpctblock.header.GetHash()`;
2. admits or ignores the announcement using
   `CalculateClaimedHeadersWork({cmpctblock.header})`;
3. calls `ProcessNewBlockHeaders(..., min_pow_checked=true)`; and
4. later reconstructs and processes the block with `min_pow_checked=true`.

Some of those operations may legitimately require an identity key. That does
not prove the complete BIP152 flow is safe after identity and PoW were split.
In particular, `min_pow_checked=true` states a fact the compact-block caller did
not establish: its threshold calculation used the header's claimed `nBits`, not
a computed CTA-SHA256 digest.

Today, a new header appears to pass through `ContextualCheckBlockHeader()` before
transaction reconstruction. That observation is not closure. The audit must
prove every path, including already-known headers, compact-block fallback,
optimistic reconstruction, requested blocks, duplicate headers, and validation
error/retry states.

Required BIP152 proofs:

1. No compact block reaches transaction reconstruction or expensive mempool
   matching unless its header has a successful CTA-SHA256 verification result.
2. Every "already known" header could only have entered the block index after
   successful CTA-SHA256 verification, including import, reindex, snapshot,
   test, RPC, and recovery paths.
3. No `min_pow_checked=true` call can suppress, bypass, or outlive the real
   verification result.
4. Claimed chainwork is never used where BIP152 relies on paid work for resource
   admission.
5. `GetHash()` is used only as identity and is never compared numerically with
   the energy target.

Until these are demonstrated and covered by tests, BIP152 remains an open
high-risk area.

### R4 — `min_pow_checked` and `pow_validated_headers` are false contracts

The inherited names collapse two different states:

```text
the peer claimed enough work
the node verified CTA-SHA256 work
```

Current callers can set `min_pow_checked=true` from claimed-chainwork threshold
calculations. Headerssync returns a field named `pow_validated_headers` even
though PRESYNC has not calculated CTA-SHA256. Later contextual verification may
currently compensate for this, but an API whose boolean says more than its
producer proved is a standing bypass risk.

These states require separate types or results. A boolean derived from claimed
`nBits` must never authorize a path that requires cryptographically verified
work.

### R5 — Headerssync counts unproved work (CONFIRMED)

Bitcoin Core checks each incoming header's SHA256d work before PRESYNC counts
it. BNG cannot use `header.GetHash()` for that check. Current headerssync:

- checks only coarse `nBits` transitions;
- adds `GetBlockProof(CBlockIndex(current))` from claimed `nBits`;
- creates REDOWNLOAD commitments from the SHA256d identity; and
- delays CTA-SHA256 until later contextual acceptance.

The commitments prove that the peer repeated the same identity chain. They do
not prove that either copy performed work. A peer can fabricate a continuous
correct-tuple identity chain and make PRESYNC count unproved work.

A complete gate requires a temporary CTAM branch cursor anchored at the known
BNG parent. BNG must rewind or replay the CTAM overlay to that parent, calculate
each candidate's CTA-SHA256 sequentially, advance the overlay only after a valid
digest, and count chainwork only after that result. The CTAM branch is an
ephemeral sparse calculation overlay; it is not a BNG side chain.

### R6 — Existing tests encode the removed Bitcoin rule

Tests that do this:

```cpp
while (!CheckProofOfWork(header.GetHash(), header.nBits, params)) {
    ++header.nNonce;
}
```

are testing SHA256d identity as PoW. Known instances remain in compact-block,
headerssync, fuzz, and generic mining helpers. Such tests can make inherited
control flow appear protected while never exercising BNG's actual work rule.

They must be replaced with deterministic CTAM proof fixtures or explicitly
restricted to identity/serialization behavior. They cannot support any claim
that a production path has verified PoW.

## Identity hash

The identity hash is returned by:

```cpp
CBlockHeader::GetHash()
```

It is the ordinary `HashWriter` hash of the serialized BNG block header. Its
purpose is to identify a block, not to prove CTAM work.

The identity hash is used for:

- the consensus block identifier;
- `hashPrevBlock` parent linkage;
- block-index and disk lookup keys;
- inventory, headers, block, and compact-block relay;
- genesis hashes and hard-coded chain parameters;
- active-chain and side-branch identity; and
- BNG block identifiers recorded in CTAM trunk metadata.

Changing `CBlockHeader::GetHash()` to return CTA-SHA256 would redefine block
identity across all of these surfaces. It must not be done as a shortcut for
proof validation.

Recommended names include:

```text
block_hash
block_id
identity_hash
GetBlockHash()
```

## Proof-of-work hash

The proof-of-work hash is the CTA-SHA256 digest produced by executing the BNG
header against the required CTAM parent state and difficulty parameters.

Conceptually:

```text
pow_hash = CTA-SHA256(
    serialized_header,
    expected.nMajorWorkCtxSize,
    expected.nMinorWorkRounds,
    required_parent_ctam_state)
```

Its purpose is only to prove that the candidate satisfies the expected energy
target at the expected memory cost:

```text
header.nBits             == expected.nBits
AND
header.nMajorWorkCtxSize == expected.nMajorWorkCtxSize
AND
header.nMinorWorkRounds  == expected.nMinorWorkRounds
AND
pow_hash                 <= target(expected.nBits)
```

The target comparison must use `expected.nBits`, not an unchecked value copied
from the incoming header. Similarly, CTAM execution must use the expected major
and minor parameters, not unchecked header values.

Recommended names include:

```text
pow_hash
work_hash
ctam_pow_hash
computed_work_hash
```

## Trusted period work

GIP-0003 treats the energy and CTAM memory difficulties as one period work
requirement:

```cpp
struct WorkRequirements {
    uint32_t nBits;
    uint16_t nMajorWorkCtxSize;
    uint8_t nMinorWorkRounds;
};
```

The expected tuple is fixed for the period and belongs to trusted per-branch
validation state. A candidate header carries a copy of that tuple, but its copy
is only a claim and must equal the trusted value.

The period transition establishes the next `WorkRequirements` once. Ordinary
proof checking consumes that value and must not repeatedly call
`GetNextWorkRequired()` or `GetNextCtamMajor()`.

## Required API separation

The low-level numeric target helper remains algorithm-independent:

```cpp
bool CheckProofOfWork(
    uint256 pow_hash,
    uint32_t expected_nBits,
    const Consensus::Params& params);
```

The consensus-facing header check binds the computed CTAM result to the full
expected tuple:

```cpp
bool CheckHeaderProofOfWork(
    const CBlockHeader& header,
    const WorkRequirements& expected,
    const uint256& computed_pow_hash,
    const Consensus::Params& params)
{
    if (header.nBits != expected.nBits ||
        header.nMajorWorkCtxSize != expected.nMajorWorkCtxSize ||
        header.nMinorWorkRounds != expected.nMinorWorkRounds) {
        return false;
    }

    return CheckProofOfWork(computed_pow_hash, expected.nBits, params);
}
```

The CTA-SHA256 computation should not be exposed as a zero-argument member such
as `header.GetPoWHash()` while it depends on external parent CTAM state. Its API
must make all consensus inputs explicit, for example:

```cpp
std::optional<uint256> ComputeCtamPowHash(
    const CBlockHeader& header,
    const WorkRequirements& expected,
    const CtamParentState& parent_state);
```

## Mining flow

```text
trusted period state supplies expected work tuple
    -> template copies expected tuple into header
    -> CTAM searches nonces using expected major/minor parameters
    -> CTAM returns a candidate nonce and PoW digest
    -> node recomputes/verifies the PoW digest
    -> node checks pow_hash <= target(expected.nBits)
    -> solved header's GetHash() becomes the block identity
```

The winning CTA-SHA256 digest does not replace the block identity hash.

## Validation flow

```text
parent branch supplies trusted expected work tuple
    -> compare every header work field with expected
    -> compute CTA-SHA256 using expected major/minor and parent CTAM state
    -> compare computed PoW hash with target(expected.nBits)
    -> use CBlockHeader::GetHash() only to identify/index/link the block
```

Validation must not accept a PoW digest supplied by a peer or an untrusted CTAM
service without deterministic recomputation. Otherwise the service becomes a
consensus oracle.

## P2P headers implications

The inherited Bitcoin check:

```cpp
CheckProofOfWork(header.GetHash(), header.nBits, params)
```

is not valid BNG proof verification. It compares the identity hash, not the
CTA-SHA256 proof hash.

`HasValidProofOfWork()` must therefore obtain or compute the CTA-SHA256 digest
and validate it against the trusted period tuple. It must not manufacture a
synthetic block-index chain merely to recalculate difficulty fields.

If CTAM proof computation is stateful, a multi-header P2P batch needs a
temporary CTAM branch/cursor that starts at the known parent state and advances
after every valid header. That state is required to compute successive PoW
hashes; it does not make the identity hash a PoW hash.

## Chainwork

Chainwork remains derived from the trusted compact energy target. It does not
come from the numeric value of the identity hash:

```text
block work contribution = work(expected.nBits)
```

Whether `nMajorWorkCtxSize` should additionally weight cumulative chainwork is
a separate GIP-0003 policy decision. It does not alter the distinction between
block identity and the computed PoW digest.

## Test migration

Most tests use `GetHash()` correctly for identity, linkage, lookup, relay, or
serialization and should not change.

Tests that grind a nonce with this pattern are exercising inherited SHA256d
behavior rather than BNG CTAM proof:

```cpp
while (!CheckProofOfWork(header.GetHash(), header.nBits, params)) {
    ++header.nNonce;
}
```

Those tests must be classified:

1. Identity, serialization, or compact-block tests should keep `GetHash()` and
   stop pretending the identity hash is a CTAM proof.
2. Consensus-validation tests must construct or obtain a deterministic CTAM
   proof hash using trusted expected work and parent CTAM state.
3. Headers-sync and anti-DoS tests must validate actual CTA-SHA256 work, using
   an in-process verifier, deterministic vectors, or an explicit CTAM proof
   fixture.
4. Pure `CheckProofOfWork()` unit tests may continue supplying synthetic
   `uint256` work hashes because they test only compact-target arithmetic.
5. Any intentionally retained SHA256d compatibility helper must be explicitly
   marked as legacy test scaffolding and must not be used for BNG consensus.

Changing tests that encode the wrong proof algorithm is necessary. Changing
`GetHash()` to preserve those tests would break block identity and consensus.

## Invariants

- `CBlockHeader::GetHash()` always means block identity.
- CTA-SHA256 output always means the proof-of-work hash.
- The proof target is `expected.nBits`.
- The CTAM computation cost is `expected.nMajorWorkCtxSize` and
  `expected.nMinorWorkRounds`.
- Incoming header work fields are claims and must equal the expected period
  tuple.
- Identity hashes are never compared with the PoW target.
- PoW hashes are never used as block-index or parent-link identifiers.

## Related note

See
[`HasValidProofOfWork-vs-ContextualCheckBlockHeader.md`](../GIP-0003-dual-mining-difficulty/HasValidProofOfWork-vs-ContextualCheckBlockHeader.md)
for the separation between period difficulty state, contextual validation, and
P2P batch proof checking.
