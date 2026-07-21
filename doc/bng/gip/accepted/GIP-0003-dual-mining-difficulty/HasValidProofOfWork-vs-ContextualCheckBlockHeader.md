# GIP-0003: `HasValidProofOfWork` vs. `ContextualCheckBlockHeader`

## Decision summary

The consensus-facing proof check must validate the complete, trusted work
requirement for the current period in one operation:

```text
header.nBits             == expected.nBits
AND
header.nMajorWorkCtxSize == expected.nMajorWorkCtxSize
AND
header.nMinorWorkRounds  == expected.nMinorWorkRounds
AND
computed_work_hash       <= target(expected.nBits)
```

The CTAM work hash must be computed with the expected major and minor
difficulties, not with unchecked values chosen by the incoming header:

```text
computed_work_hash = CTA-SHA256(
    header,
    expected.nMajorWorkCtxSize,
    expected.nMinorWorkRounds,
    required_parent_state)
```

`header.nBits` and `header.nMajorWorkCtxSize` are peer-supplied claims. Neither
is an authority. The target comparison must use `expected.nBits`, and CTAM must
run with `expected.nMajorWorkCtxSize`.

The expected tuple is fixed for a period. It should be established once by the
branch's difficulty-state transition and then carried as trusted validation
state. `HasValidProofOfWork()` should receive that state. It should not call
`GetNextWorkRequired()` or `GetNextCtamMajor()` and should not build synthetic
block indexes.

## Low-level primitive versus complete header proof

The inherited numerical helper remains useful:

```cpp
bool CheckProofOfWork(
    uint256 work_hash,
    uint32_t expected_nBits,
    const Consensus::Params& params);
```

It implements only the numeric operation:

```text
work_hash <= target(expected_nBits)
```

It must be wrapped by a complete header-proof check that binds all header work
fields to the trusted period requirement:

```cpp
bool CheckHeaderProofOfWork(
    const CBlockHeader& header,
    const WorkRequirements& expected,
    const uint256& computed_work_hash,
    const Consensus::Params& params)
{
    if (header.nBits != expected.nBits ||
        header.nMajorWorkCtxSize != expected.nMajorWorkCtxSize ||
        header.nMinorWorkRounds != expected.nMinorWorkRounds) {
        return false;
    }

    return CheckProofOfWork(computed_work_hash, expected.nBits, params);
}
```

The low-level helper may accept an `nBits` argument, but the consensus-facing
caller must pass `expected.nBits`, not `header.nBits`.

## Where the expected period requirement comes from

Both difficulty dimensions are fixed during a period. Model them as one piece
of branch validation state:

```cpp
struct WorkRequirements {
    uint32_t nBits;
    uint16_t nMajorWorkCtxSize;
    uint8_t nMinorWorkRounds;
};
```

For genesis, this tuple comes from the network's consensus parameters/genesis
configuration. For subsequent periods:

1. the current period uses the tuple already stored in branch state;
2. at the period boundary, the completed period's timing data produces the one
   permitted next tuple;
3. that next tuple is stored on the resulting branch/index state; and
4. every header in that period is checked against the stored tuple.

Conceptually, each accepted branch index can cache the complete requirement for
its next child:

```cpp
const WorkRequirements& expected = pindexPrev->next_work_requirements;
```

When an index is created, its next-child state is either copied unchanged or
updated once at a boundary:

```cpp
index.next_work_requirements = WorkRequirements::FromHeader(index);

if (NextBlockStartsNewDifficultyPeriod(index)) {
    index.next_work_requirements =
        CalculateNextPeriodWork(index.completed_period_state);
}
```

The exact cache location can be `CBlockIndex`, a dedicated per-branch
`DifficultyState`, or a validation cursor. The important point is that proof
checking consumes a trusted expected tuple; it does not rediscover that tuple
from each untrusted header.

Branch context is needed only to create or select the trusted period state. It
is not needed by the numeric target comparison. A side branch must carry its
own period state because it may have different MTP and retarget history.

On BNG mainnet and signet, where temporary minimum-difficulty blocks are
disabled, `nBits` is fixed within the period. BNG testnet, testnet4, and regtest
currently enable `fPowAllowMinDifficultyBlocks`; that inherited exception makes
`nBits` candidate-time-dependent during eligible energy weeks. If BNG requires
strict period-fixed `nBits` on every network, that exception must be disabled or
explicitly removed from the BNG difficulty rules.

The period-state transition may reuse the current `GetNextWorkRequired()` and
`GetNextCtamMajor()` calculations internally. Those functions must not be
called from `HasValidProofOfWork()` for every header.

## Analysis of the current experimental function

The current implementation has this shape:

```cpp
bool HasValidProofOfWork(const std::vector<CBlockHeader>& headers,
                         const CBlockIndex* chain_start,
                         const Consensus::Params& params)
{
    // Build synthetic CBlockIndex entries.
    // Call GetNextWorkRequired() and GetNextCtamMajor().
    // Compare the fields carried by each header with those results.
}
```

This implementation has several architectural problems:

1. It does not calculate a proof hash.
2. It never checks `work_hash <= target(nBits)`.
3. Its name says “proof of work,” but it validates only difficulty transitions.
4. It duplicates the authoritative checks already performed by
   `ContextualCheckBlockHeader()`.
5. It calls itself stateless while depending on `chain_start` and ancestor
   history.
6. It returns `true` for an unknown parent, which may be appropriate for a
   non-authoritative prefilter but is not proof validation.
7. It builds a synthetic block-index chain solely because the difficulty
   functions expect `CBlockIndex` ancestry. That is an adapter for contextual
   derivation, not proof checking.
8. The P2P caller subsequently passes `min_pow_checked=true`, even though this
   function has not checked any proof.

The synthetic chain is capable of deriving branch-relative expected fields for
a batch. The calculation itself is not the main problem; it is being performed
in the wrong abstraction and is being reported as completed proof validation.

If a bulk difficulty-transition prefilter is retained for diagnostics or early
rejection, it should be named accordingly, for example:

```cpp
HasValidDifficultyTransitions(...)
```

It must not cause callers to claim that proof of work has been checked.

## The CTAM work hash is not `CBlockHeader::GetHash()`

BNG currently has two distinct hashes:

- `CBlockHeader::GetHash()` is the ordinary `HashWriter` hash of the serialized
  header and serves as the block identifier; and
- the CTAM backend returns a CTA-SHA256 digest used as the proof-of-work result.

Consequently, restoring this inherited call literally would check the wrong
algorithm:

```cpp
CheckProofOfWork(header.GetHash(), header.nBits, params); // wrong for CTAM PoW
```

The simple numeric `pow.cpp` API remains useful. It must receive the
independently computed CTAM digest and the trusted period target:

```cpp
CheckProofOfWork(ctam_work_hash, expected.nBits, params);
```

Before that call, the complete proof checker must require
`header.nBits == expected.nBits` and
`header.nMajorWorkCtxSize == expected.nMajorWorkCtxSize`. The CTAM digest must
also have been computed using the expected major/minor parameters. The
parameter should be called `work_hash`, rather than just `hash`, to make the
distinction explicit.

Conversion from the CTAM digest byte array to `uint256` must define byte order
unambiguously. The current CTAM code compares a big-endian byte array
lexicographically, while Bitcoin's `uint256` and `arith_uint256` conventions can
make an implicit conversion reverse the intended numeric order. This conversion
needs a test vector before the shared helper replaces the local comparison.

## Recommended API ownership

The following separation keeps `pow.cpp` at the center of consensus difficulty
and target validation without making it responsible for CTAM transport or
mutable server state.

### `pow.cpp`

```cpp
std::optional<arith_uint256> DeriveTarget(
    uint32_t nBits,
    const uint256& pow_limit);

bool CheckProofOfWork(
    uint256 work_hash,
    uint32_t nBits,
    const Consensus::Params& params);

bool CheckHeaderProofOfWork(
    const CBlockHeader& header,
    const WorkRequirements& expected,
    const uint256& computed_work_hash,
    const Consensus::Params& params);
```

The period-state transition code, outside `HasValidProofOfWork()`, may reuse
`GetNextWorkRequired()`/`GetNextCtamMajor()` to produce the next trusted
`WorkRequirements` value.

### CTAM proof engine

```cpp
std::optional<uint256> ComputeCtamWorkHash(
    const CBlockHeader& header,
    const WorkRequirements& expected,
    const CtamParentState& parent_state);
```

The proof engine computes the algorithm-specific result using
`expected.nMajorWorkCtxSize` and `expected.nMinorWorkRounds`. It does not use
unchecked header values to choose the cost of the computation and does not
decide which difficulty consensus permits.

### `ContextualCheckBlockHeader()`

```cpp
const WorkRequirements& expected = ExpectedPeriodWork(pindexPrev);

const auto work_hash = verifier.ComputeCtamWorkHash(
    block, expected, StateFor(pindexPrev));

if (!work_hash ||
    !CheckHeaderProofOfWork(block, expected, *work_hash, params)) {
    return invalid_proof;
}
```

This is one combined consensus-facing proof invariant. Implementation may use
different rejection reasons for an incorrect energy field, incorrect memory
field, or high work hash, but it must not use the header's claimed tuple as the
expected tuple.

## P2P batch verification

There are two possible CTAM proof models, and they lead to different P2P APIs.

### Stateless or self-contained proof

If the CTAM work hash can be recomputed locally from the header and committed
consensus data without mutable external state, the inherited batch shape can be
restored:

```cpp
bool HasValidProofOfWork(
    std::span<const CBlockHeader> headers,
    const WorkRequirements& expected,
    const Consensus::Params& params)
{
    return std::ranges::all_of(headers, [&](const CBlockHeader& header) {
        const auto work_hash = ComputeCtamWorkHash(header, expected);
        return work_hash && CheckHeaderProofOfWork(
            header, expected, *work_hash, params);
    });
}
```

This function validates one period slice. The caller supplies the trusted,
fixed period requirement. It does not pass `chain_start`, call
`GetNextWorkRequired()`/`GetNextCtamMajor()`, construct `CBlockIndex` objects,
or update difficulty state.

If a P2P headers message crosses a period boundary, the caller splits it into
period slices. The branch difficulty-state owner supplies one expected tuple
for each slice. Boundary calculation remains outside proof checking.

This is the closest match to the original Bitcoin Core architecture and the
preferred shape for a cheap P2P anti-DoS proof check.

### Stateful proof

If CTA-SHA256 genuinely requires the accumulated CTAM state of the candidate's
parent, the proof cannot be validated from an isolated header. Some branch
context is unavoidable. It should be expressed as proof-engine state rather
than as difficulty derivation hidden inside `HasValidProofOfWork()`:

```cpp
auto proof_cursor = ctam_verifier.BeginTemporaryBranch(parent_ctam_state);

for (const CBlockHeader& header : period_headers) {
    const auto work_hash = proof_cursor.ComputeAndAdvance(header, expected);
    if (!work_hash ||
        !CheckHeaderProofOfWork(header, expected, *work_hash, params)) {
        return false;
    }
}
```

Here CTAM parent state is used only to compute the stateful proof. The fixed
`expected` tuple is supplied independently by the period-state owner. The proof
check never calls the `GetNext*` functions.

Hiding this state dependency behind a global “current CTAM trunk” would only
make the dependency implicit. It would also validate side branches against the
wrong parent state.

## Current multi-header state-progression problem

The current CTAM verification path checks that the daemon trunk matches the
candidate's parent and then performs a replay with `keep_branch=false`. It does
not advance the daemon trunk or a temporary verification branch.

`ProcessNewBlockHeaders()` then validates headers sequentially. After header 1
is accepted into the block index, header 2 requires CTAM state corresponding to
header 1. The verification replay for header 1 did not preserve that state, so
the current daemon-trunk precondition cannot normally be satisfied for header
2 in the same new batch.

This is separate from difficulty validation. If proof verification remains
stateful, batch validation needs a temporary branch/cursor that advances after
each valid header and is discarded after the batch. Calling the contextual
difficulty functions on synthetic indexes does not solve CTAM state
progression.

## Anti-DoS semantics

Bitcoin Core's early `HasValidProofOfWork()` check supports headers-first sync
because an attacker must perform the claimed work before the node stores and
accounts the header chain.

Checking only that a peer copied the fixed period's `nBits` and
`nMajorWorkCtxSize` does not provide this property. The combined invariant must
also compute the CTAM work using that expected memory requirement and compare
the resulting hash against `expected.nBits`. An attacker can otherwise copy the
correct fields into arbitrarily many headers with arbitrary nonces. A
field-equality-only check must not justify `min_pow_checked=true` or
claimed-chainwork accounting.

Before BNG relies on headers-first synchronization, one of these must be true:

1. the node cheaply and locally verifies the actual CTAM work digest for every
   header;
2. a stateful temporary CTAM branch verifies and advances across the batch; or
3. the headers-sync anti-DoS protocol is redesigned so it does not trust
   unverified claimed CTAM work.

Difficulty-field equality is useful as a cheap rejection before expensive proof
execution, but it is not an anti-DoS proof by itself.

## Test migration impact

`CBlockHeader::GetHash()` must not be changed to return the CTA-SHA256 work
digest merely to preserve the inherited proof-check call shape. `GetHash()` is
the block identifier throughout BNG. Changing it would alter or invalidate:

- genesis hashes and hard-coded chain parameters;
- `hashPrevBlock` linkage;
- block-index keys and disk lookups;
- inventory, headers, compact-block, and block-relay identifiers;
- CTAM trunk metadata keyed by BNG block hash; and
- a large number of serialization, validation, and networking fixtures.

Most uses of `GetHash()` are correct identity uses and require no migration.
Only tests that treat that identity hash as the proof hash are conceptually
wrong under CTA-SHA256. The current direct cases include:

- `src/test/blockencodings_tests.cpp`, which grinds nonces with
  `CheckProofOfWork(block.GetHash(), block.nBits, ...)`;
- `src/test/fuzz/p2p_headers_presync.cpp`, which constructs apparently worked
  headers from `header.GetHash()`;
- `src/test/headers_sync_chainwork_tests.cpp`, which grinds the starting header
  using the identity hash; and
- `src/test/util/mining.cpp`, whose generic block builder uses the inherited
  SHA256d nonce loop.

Those tests currently pass by exercising legacy SHA256d target math, not by
constructing valid BNG CTAM proofs. They should be classified and migrated:

1. Tests concerned only with serialization, compact-block reconstruction, or
   identity linkage should keep using `GetHash()` but should not claim that
   doing so creates CTAM proof of work. They may use a deliberately non-
   validating fixture where proof validity is irrelevant.
2. Tests that submit headers or blocks through consensus validation must obtain
   a CTA-SHA256 work digest computed with the trusted `WorkRequirements` and
   parent CTAM state, then satisfy `expected.nBits`.
3. Headers-sync and anti-DoS tests need a deterministic CTAM proof fixture or an
   injected in-process proof engine. Continuing to grind `GetHash()` would test
   the wrong security property.
4. Unit tests of the pure `CheckProofOfWork(work_hash, nBits, params)` numeric
   helper remain valid when they supply explicit synthetic work hashes. That
   helper is algorithm-agnostic once the correct work digest has been computed.
5. If a small number of upstream compatibility tests intentionally retain the
   SHA256d path, the helper must be explicitly named/gated as legacy test
   scaffolding so its result cannot be confused with BNG consensus proof.

The migration will touch several tests, but separating block identity from the
work digest avoids a much larger and consensus-breaking rewrite. The failing
tests expose inherited assumptions that no longer match BNG's proof algorithm;
they should not be preserved by making `GetHash()` serve two incompatible
meanings.

## Recommended implementation changes

1. Remove the current synthetic-index implementation from
   `HasValidProofOfWork()`.
2. Represent the period's fixed energy, major, and minor requirements as one
   trusted `WorkRequirements` value attached to branch validation state.
3. Pass that expected value into the consensus-facing proof check; never use
   `header.nBits` as the authoritative target.
4. Compute CTAM work with `expected.nMajorWorkCtxSize` and
   `expected.nMinorWorkRounds`, after rejecting a mismatched header tuple.
5. Run `GetNextWorkRequired()`/`GetNextCtamMajor()` only in the period-state
   transition that establishes the next trusted tuple, not inside the bulk
   proof checker.
6. If stateful CTAM proof is retained, pass an explicit CTAM verification cursor
   initialized from trusted parent state.
7. Keep the pure `CheckProofOfWork(work_hash, expected.nBits, params)` numeric
   target comparison in `pow.cpp` and use it for the CTAM digest after defining
   byte order.
8. Do not set `min_pow_checked=true` after checking only declared difficulty
   fields.
9. Add multi-header tests that cross ordinary blocks, retarget boundaries, and
   side branches, and demonstrate that CTAM proof state advances correctly.
10. Add a test proving that correct difficulty fields plus an invalid nonce do
   not pass the P2P anti-DoS proof check.

The result is one explicit proof condition:

```text
header work tuple == trusted period work tuple
AND
CTA-SHA256(header, trusted memory parameters, trusted parent state)
    <= target(trusted period nBits)
```
