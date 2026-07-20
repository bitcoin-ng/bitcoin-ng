# Retarget scenario 6 (optional) — deterministic C++ mirror of the clamp math

## Purpose

The functional tests above are integration tests: every assertion passes through CTAM mining and
regtest timing, both of which introduce nondeterminism (see
[`00-shared-test-harness.md`](00-shared-test-harness.md#caveats) caveat 1). Exact integer clamp
values are better proven daemon-free and timing-free, directly against `CalculateNextWorkRequired`
and `GetNextCtamMajor` over a synthetic `CBlockIndex` chain with known timestamps.

## Test

`src/test/biweekly_difficulty_tests.cpp` (does not exist yet):

- **Energy**: over a synthetic `CBlockIndex` chain with known times, the week-gated recompute must
  return bit-for-bit what `CalculateNextWorkRequired` returns for the same inputs.
- **Memory**: `GetNextCtamMajor` over known times returns `clamp(prev + delta, 27, MAX)` with
  `delta ∈ [-2, +2]` derived from the identically clamped timespan ratio — the daemon-free proof
  that the memory jump limit *is* the Bitcoin Core jump limit, just expressed as an exponent.

## Implementation status

**Not implemented.** No `src/test/biweekly_difficulty_tests.cpp` (or equivalent) exists; the only
related C++ unit test file is the inherited `src/test/pow_tests.cpp`, which
[`pow-retarget-diff-tests.md`](../pow-retarget-diff-tests.md) §4 notes was "retuned for
frozen-default regtest" rather than extended to cover the GIP-0003 week-gated schedule. This
remains explicitly optional per the original test plan — the functional tests above are the
required coverage; this mirror is a nice-to-have that removes CTAM/timing as variables when
debugging a clamp-math discrepancy.

## Success criteria

- Energy and memory clamp math match their functional-test counterparts bit-for-bit, computed
  without CTAM or wall/mock-clock timing as a source of nondeterminism.
