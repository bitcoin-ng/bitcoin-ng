# GIP-0003: Identity Hash vs. Proof-of-Work Hash

## Decision

BNG has two different hashes with different consensus responsibilities:

```text
identity hash != proof-of-work hash
```

They must remain separate in code, validation, P2P logic, diagnostics, and
tests. A function or variable must not use the generic word `hash` where the
distinction affects correctness.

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
