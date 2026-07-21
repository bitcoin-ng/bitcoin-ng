# P2P header relay scenario 1 — bad energy and/or bad memory difficulty must both be filtered

## Purpose

Incoming headers arrive from two different sources with two different trust models:
locally CTAM-mined blocks are correct by construction (`node::CtamMiningBackend::SolveHeader`
independently re-verifies its own winning digest before ever returning, see
[`src/node/ctam_miner.cpp:249-258`](../../../../../../src/node/ctam_miner.cpp#L249-L258)), but
headers arriving from a P2P peer are untrusted input and need to be filtered before the node
spends real work on them.

`HasValidProofOfWork()` ([`src/validation.cpp:4158`](../../../../../../src/validation.cpp#L4158),
declared in [`src/validation.h:432`](../../../../../../src/validation.h#L432)) is the cheap,
stateless anti-DoS pre-filter net_processing runs over an entire incoming `headers` batch before
paying for any per-header work — `PeerManagerImpl::CheckHeadersPoW()`
([`src/net_processing.cpp:2482`](../../../../../../src/net_processing.cpp#L2482)), called from
`ProcessHeadersMessage()` with the batch's real parent looked up once at
[`src/net_processing.cpp:2853`](../../../../../../src/net_processing.cpp#L2853). Since GIP-0003
made difficulty two-dimensional (`nBits` energy difficulty *and* `nMajorWorkCtxSize` memory/CTAM
context difficulty — both frozen-or-retargeted together per the alternating-week schedule, see
[`energy-vs-mem.md`](../energy-vs-mem.md)), this pre-filter has to reject a header whose *either*
dial doesn't match what the current epoch demands — not just the energy one. It walks a
short-lived synthetic `CBlockIndex` chain seeded from the batch's real parent and calls the same
`GetNextWorkRequired()`/`GetNextCtamMajor()` the authoritative per-header check
(`ContextualCheckBlockHeader`, [`src/validation.cpp:4227-4232`](../../../../../../src/validation.cpp#L4227-L4232))
uses, so the two can't drift apart. It does not (and structurally cannot, statelessly) verify the
real CTA-SHA256 digest — that stays a per-header, trunk-state-sequential check further down
(`CheckCtamProofOfWork`/`VerifyHeader`), which still runs unconditionally for every header
regardless of what this pre-filter decides.

The risk this scenario guards against: a prior version of this function only re-checked the
legacy, pre-CTAM Bitcoin Core formula (`SHA256d(header) <= target(nBits)`), which has no
relationship to BNG's actual proof-of-work and rejected essentially all legitimately CTAM-mined
multi-header batches (see `broken_tests.md` bucket B in the repo root for the incident writeup).
The fix restores real filtering, but only energy- and memory-mismatch cases individually have been
manually exercised so far (2026-07-21) — not the combination, and not via an actual P2P-shaped
test.

Uses the shared harness in [`00-shared-test-harness.md`](00-shared-test-harness.md).

## Test

```python
def test_mismatched_difficulty_headers_filtered(self):
    # Two nodes, real P2P link (not submitblock/RPC), so this exercises
    # ProcessHeadersMessage -> CheckHeadersPoW -> HasValidProofOfWork, not just
    # ContextualCheckBlockHeader in isolation.
    miner, victim = self.nodes[0], self.nodes[1]
    expected_bits = self.expected_next_bits(miner)
    expected_ctx = self.expected_next_ctx_size(miner)

    # Case A: bad energy difficulty only, memory difficulty correct.
    bad_energy = self.build_header(miner, nbits=self.bump_bits(expected_bits), ctx_size=expected_ctx)
    # Case B: bad memory difficulty only, energy difficulty correct.
    bad_memory = self.build_header(miner, nbits=expected_bits, ctx_size=expected_ctx + 1)
    # Case C: both dials wrong simultaneously -- must not "cancel out" or be
    # accidentally accepted because *some* field matches something.
    bad_both = self.build_header(miner, nbits=self.bump_bits(expected_bits), ctx_size=expected_ctx + 1)

    for bad_header in (bad_energy, bad_memory, bad_both):
        with victim.assert_debug_log(["header with invalid proof of work"]):
            self.send_header_and_wait_for_disconnect_or_reject(victim, bad_header)
        assert victim.getblockcount() == 0  # never advanced past genesis

    # Control: exactly-expected values over the same P2P path are accepted.
    good_header = self.build_header(miner, nbits=expected_bits, ctx_size=expected_ctx)
    self.send_header_and_wait_for_acceptance(victim, good_header)
```

`bump_bits` should produce a *valid-shaped* but wrong `nBits` (a legal compact target, just not
the one `GetNextWorkRequired` demands) — not a malformed encoding, since that's a different
(already-covered) failure path. Case C matters on its own: a filter that only checks one dial, or
short-circuits on the first mismatch without a real `&&`/independent-AND semantics, could have a
blind spot where a specific combination slips through that neither single-dial case would catch.

## Related: genesis/fresh-daemon edge case found while exercising this (2026-07-21)

Manually reproducing this with `wallet_basic.py` surfaced a related, narrower, *pre-existing* bug
worth its own test once fixed: a node whose local CTAM daemon has never committed a block (a
freshly-provisioned per-node daemon, or a late-joining node catching up from genesis in one big
headers batch) can fail to verify even a genuinely-valid first header. `RequireCtamTrunkState`'s
zero-state shortcut ([`src/node/ctam_miner.cpp:79-81`](../../../../../../src/node/ctam_miner.cpp#L79-L81))
requires `trunk_key == 0 && !bng_height && !bng_block_hash`, but a fresh daemon's `trunk_key` can
already be non-zero (e.g. from the `EnsureContextSize` call `VerifyHeader` itself makes just
before this check) even though it has genuinely never committed anything — observed as `CTAM
status is missing bng_height; cannot prove trunk state matches BNG chain prefix` →
`high-hash`/`proof of work failed` on a node's very first received header. This is a distinct bug
from the pre-filter above (it's in the real, per-header, trunk-sequential check, not the batch
pre-filter) and needs its own root-cause pass before a regression test can be written for it.

## Implementation status

**Not implemented as an automated test.** The `HasValidProofOfWork()` fix itself is implemented
and manually verified against `wallet_basic.py` (both a single-dial-correct multi-header batch,
and — for the genesis edge case above — a late-joining fourth node), but there is no dedicated
functional test exercising the P2P header-relay path with deliberately mismatched energy and/or
memory difficulty, individually or combined. Needs `build_header`/`send_header_and_wait_for_*`
harness helpers that speak raw `headers` P2P messages (via a `P2PInterface`, not RPC
`submitblock`) so the assertion is against `CheckHeadersPoW`'s actual `Misbehaving` path, not
`ContextualCheckBlockHeader` in isolation — those are two different call sites with two different
failure signatures (see `ContextualCheckBlockHeader.md`).

## Success criteria

- A header with only `nBits` wrong is rejected via `CheckHeadersPoW` before any CTAM round-trip.
- A header with only `nMajorWorkCtxSize` wrong is rejected the same way.
- A header with *both* wrong is rejected the same way (no blind spot in the AND).
- A header with both exactly correct is accepted and proceeds to the real per-header check.
- None of the above cause a false rejection of a legitimately CTAM-mined multi-header batch
  (the regression this scenario exists to prevent).
