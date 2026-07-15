# GIP-0003: `ContextualCheckBlockHeader` Responsibilities

## Purpose

`ContextualCheckBlockHeader()` is the inherited Bitcoin Core validation stage for header rules that cannot be checked from a candidate header alone. It runs after the candidate's parent (`pindexPrev`) is known, which makes it the correct place to enforce GIP-0003's parent- and history-dependent difficulty rules.

This note distinguishes difficulty-field validation from CTAM proof-of-work validation. They are separate consensus responsibilities and must not be conflated.

## Context-free versus contextual validation

`CheckBlockHeader()` can enforce properties that require only the candidate header, including:

- the fixed BNG header size;
- the absolute floor for `nMajorWorkCtxSize`;
- the allowed range or fixed value for `nMinorWorkRounds`; and
- other structurally self-contained header rules.

It cannot determine whether a candidate carries the correct next difficulty. That calculation requires the parent height, parent median time past, previous difficulty values, and potentially earlier blocks in the adjustment interval.

`ContextualCheckBlockHeader()` receives `pindexPrev` and therefore owns those checks.

## Required GIP-0003 checks

For every candidate header, the node derives the expected values from the candidate's actual parent branch:

```text
expected_energy = GetNextWorkRequired(pindexPrev, candidate, consensus_params)
expected_major  = GetNextCtamMajor(pindexPrev, consensus_params)
expected_minor  = BNG_MINOR_WORK_ROUNDS_FIXED
```

It then requires:

```text
candidate.nBits                == expected_energy
candidate.nMajorWorkCtxSize    == expected_major
candidate.nMinorWorkRounds     == expected_minor
```

The existing rejection reason for an incorrect `nBits` is `bad-diffbits`. GIP-0003 adds `bad-ctam-major` for an incorrect `nMajorWorkCtxSize`. The existing context-free minor-round rejection may remain in `CheckBlockHeader()` because the expected value is currently constant and does not require parent state.

### Carry-forward rule

Outside an eligible memory-difficulty adjustment boundary:

```text
GetNextCtamMajor(pindexPrev, params) = pindexPrev->nMajorWorkCtxSize
```

Therefore, `nMajorWorkCtxSize` cannot change in an arbitrary block. It changes only when all GIP-0003 scheduling conditions are met: the appropriate retarget boundary and memory-adjustment week derived from the parent median time past.

At an eligible boundary, `GetNextCtamMajor()` deterministically calculates the new exponent from the agreed adjustment window and limits. A miner does not choose the new value.

The energy field follows the corresponding rule: it either carries forward or is deterministically recalculated at an eligible energy-difficulty boundary.

## Branch and reorg behavior

All expected values MUST be calculated from `pindexPrev`, not from the active-chain tip. A candidate on a side branch may have a different:

- median time past and week parity;
- retarget boundary history;
- observed adjustment timespan; or
- current major-work exponent.

Using the active tip would reject valid forks and could accept an invalid difficulty transition on another branch. Reorg handling requires no special exception: each header is checked against its own parent history.

## CTAM proof validation is a separate check

Validating the difficulty tuple does not prove that the miner performed valid CTAM work. Conversely, successfully hashing a header with CTAM does not prove that the header contains the consensus-required difficulty values.

These checks are separate:

1. **Difficulty transition validation** determines the only permitted values for `nBits`, `nMajorWorkCtxSize`, and `nMinorWorkRounds` at this position in this branch.
2. **Proof-of-work validation** determines whether the candidate's mining result satisfies the proof algorithm and target using that validated tuple.

The current implementation calls `CheckCtamProofOfWork(block, pindexPrev)` from `ContextualCheckBlockHeader()` when the CTAM backend is enabled. It passes the parent height and hash to `CtamMiningBackend::VerifyHeader()`. This placement reflects the current backend's branch-state requirements, but it must not substitute for `GetNextCtamMajor()` enforcement.

More importantly, consensus acceptance MUST NOT vary according to a local runtime option or the availability of an external REST service. Before production activation, GIP-0003 requires one deterministic verification rule that every validating node executes. If proof verification remains parent-state-dependent, it may remain in `ContextualCheckBlockHeader()` or a consensus helper called from it. If the final proof can be checked from the header alone, its cryptographic check may move to `CheckBlockHeader()`. Either arrangement must produce identical acceptance results on every node.

## Required validation order

The recommended order in `ContextualCheckBlockHeader()` is:

1. derive and compare the expected energy difficulty;
2. derive and compare the expected CTAM major difficulty;
3. perform any parent-dependent proof-of-work verification;
4. apply inherited timestamp, time-warp, and version rules.

Cheap deterministic field checks should precede potentially expensive CTAM verification. A header with an impossible difficulty transition should be rejected without invoking the proof engine.

## Current code status

As of 2026-07-15:

- `nBits` is derived with `GetNextWorkRequired()` and contextually enforced with `bad-diffbits`;
- `nMajorWorkCtxSize` is only checked against the absolute floor in `CheckBlockHeader()`;
- block assembly hardcodes `nMajorWorkCtxSize` to `BNG_MAJOR_WORK_CTX_SIZE_DEFAULT` (`27`);
- no `GetNextCtamMajor()` implementation or `bad-ctam-major` contextual comparison exists; and
- CTAM proof verification is conditionally delegated through `CtamMiningBackend` when that backend is enabled.

Thus, the GIP-0003 memory-difficulty transition is not implemented yet. Any candidate value at or above the floor currently passes the difficulty-field checks.

## Implementation checklist

- Add `GetNextCtamMajor(pindexPrev, consensus_params)` to the difficulty module.
- Make its non-adjustment result exactly the parent's value.
- Use parent median time past for week selection.
- Apply the specified adjustment window, exponent conversion, floor, and step limits at eligible boundaries.
- Populate templates from `GetNextCtamMajor()` instead of a constant.
- Compare the candidate field with `GetNextCtamMajor()` in `ContextualCheckBlockHeader()` and reject `bad-ctam-major` before CTAM proof verification.
- Test active-chain and side-branch transitions on both sides of week and retarget boundaries.
- Remove any consensus acceptance dependency on whether a local CTAM REST backend is configured.

## Test requirements

Tests must demonstrate:

- unchanged `nMajorWorkCtxSize` is accepted between adjustment boundaries;
- any increase or decrease between boundaries is rejected with `bad-ctam-major`;
- the exact expected change is accepted at an eligible memory boundary;
- a different change at that boundary is rejected;
- the major value carries forward during energy-adjustment weeks;
- calculations use parent median time past rather than candidate time;
- side branches are evaluated from their own parents; and
- enabling or disabling an optional mining backend does not change consensus acceptance.

## Relationship to other GIPs

- GIP-0004 supplies the extended header and CTAM integration used by the current prototype.
- GIP-0003 defines when the energy and major CTAM difficulty fields may change.
- GIP-0009 uses the same contextual-validation pattern for the history MMR root, but it is an independent consensus rule.
