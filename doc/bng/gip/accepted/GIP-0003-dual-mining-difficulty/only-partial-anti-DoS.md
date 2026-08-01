# GIP-0003: only partial anti-DoS in `ProcessHeadersMessage`

## Summary

`ProcessHeadersMessage` now performs a meaningful early filter before headers
enter headerssync's claimed-chainwork accounting. For an eligible batch it
rejects headers whose claimed work tuple differs from trusted chain state.

This is still only a **partial anti-DoS improvement**. The early filter does not
calculate CTA-SHA256 and therefore does not prove that the sender performed the
claimed work. A peer can fabricate arbitrarily many headers containing the
correct tuple and force later processing.

The complete design and implementation status are tracked in
[`unified-pow-check.md`](unified-pow-check.md), especially §6 and §6.1.

## Difference from Bitcoin Core

Bitcoin Core's work digest is the header's own SHA256d hash. It is
self-contained: Core can run
`CheckProofOfWork(header.GetHash(), header.nBits, params)` without knowing the
header's parent, height, or expected difficulty. Therefore every incoming
header—including a genuinely unconnecting announcement and every PRESYNC
continuation—must demonstrate the work claimed by its `nBits` before
headerssync consumes that claim.

That context-free check does **not** prove that `nBits` is the exact value
required by consensus. Core checks the exact difficulty later, after resolving
the parent; headerssync also bounds transitions with
`PermittedDifficultyTransition`. The early anti-DoS property comes from the
fact that producing a SHA256d digest below even the claimed target costs work.

BNG cannot substitute `header.GetHash()` in that check. The header's SHA256d
hash is its identifier, while its proof digest is stateful CTA-SHA256. Producing
the CTA-SHA256 digest requires the parent's CTAM state. Consequently, merely
checking that a BNG header claims the exact consensus tuple is stronger schedule
validation than Core performs at this point, but it is weaker anti-DoS
validation: the correct tuple remains free to copy.

| Incoming header state | Bitcoin Core | BNG currently |
|---|---|---|
| First parent in the block index | checks SHA256d work immediately; checks exact difficulty contextually | checks the exact tuple early when eligible; checks CTA-SHA256 contextually |
| PRESYNC continuation whose parent is held only by headerssync | still checks SHA256d work because no parent state is needed | checks compact-target sanity only; headerssync does not yet carry a CTAM verification lineage |
| Genuinely unknown parent | still checks SHA256d work, then handles it as unconnecting | cannot calculate CTA-SHA256; checks compact-target sanity, then handles it as unconnecting |

For a continuous BNG batch whose first parent is known, exact tuple derivation
does not need the active-tip-period shortcut. Starting at that parent, the node
can construct temporary indices and replay `GetNextWorkRequirements` once per
header. This derives the branch-correct tuple at ordinary heights, retarget
boundaries, ENERGY/MEMORY switches, and min-difficulty blocks before making any
CTAM call. That stronger prefilter is the next local improvement, but it still
becomes a full Bitcoin-Core-equivalent work gate only if CTA-SHA256 is also
verified for each header.

## What happens before headerssync

For every non-empty `HEADERS` batch, `ProcessHeadersMessage` first checks that
the headers form a continuous chain. It then resolves the first header's parent
and snapshots the active tip under one `cs_main` acquisition.

The active-tip tuple is authoritative only when:

1. the first parent exists in the block index;
2. the entire batch lies strictly inside the active tip's current retarget
   period, without including a retarget-boundary header;
3. the first parent and active tip share the same block at the period-start
   height; and
4. per-block minimum difficulty is disabled.

For such a batch, `HasValidProofOfWork` calls the header-only
`CheckHeaderProofOfWork` for every header. That check binds all peer-controlled
work fields to the trusted `WorkRequirements`:

- `nBits`;
- `nMajorWorkCtxSize`; and
- `nMinorWorkRounds`.

It also rejects an unusable compact target. A mismatch is rejected through
`CheckHeadersPoW` before headerssync uses the batch's claimed chainwork.

This works for a known side branch inside the period as long as it shares the
active chain's period-boundary block. The requirement is **branch-period
constant**, not globally constant for every branch at the same height.

## Conservative fallback

The active-tip tuple is not used for:

- a retarget-boundary header;
- a batch crossing a retarget boundary;
- a batch from an earlier or later period;
- a branch with a different period-boundary ancestor;
- an unknown first parent; or
- a min-difficulty network.

Those cases receive compact-target sanity checking only. They must not be
punished for a tuple mismatch that the prefilter cannot establish from trusted
state.

`PermittedDifficultyTransition` does not close this gap. It provides only a
coarse bound for `nBits`; it does not derive exact `nBits`, check the two CTAM
difficulty fields, or verify a CTA-SHA256 digest.

## Why this is not a complete work gate

The early overload of `CheckHeaderProofOfWork` checks the header's work
**claim**, not its proof. The actual CTA-SHA256 digest requires the candidate's
parent lineage and a CTAM daemon round-trip. It remains in
`ContextualCheckBlockHeader`, where the digest-bearing overload performs the
complete check after the cheap tuple prefilter.

Consequently:

- malformed targets and false difficulty claims are rejected early;
- correct-tuple header fabrication is still cheap;
- unknown-parent batches cannot be assigned an invalid-work verdict merely
  because CTAM lacks their lineage; and
- low-work PRESYNC continuations often fall back after their parent exists only
  in `HeadersSyncState`, not the block index.

The last point means coverage is message-local today. Extending the tuple check
through multi-message PRESYNC requires carrying a trusted branch-period cursor
inside headerssync and segmenting it at every retarget boundary.

## Verdict

The implementation adds useful early anti-DoS filtering to
`ProcessHeadersMessage`, but it does not restore Bitcoin Core's cryptographic
work gate. It should be described as **difficulty-claim filtering**, followed
eventually by contextual CTA-SHA256 verification—not as proof that unsolicited
headers already carry valid work.
