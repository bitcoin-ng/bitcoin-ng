# ARCHIVED — `HasValidProofOfWork` vs. `ContextualCheckBlockHeader`

**Superseded 2026-08-03. Not normative.**

> **Current rules: [`../spec/02-work-requirements.md`](../spec/02-work-requirements.md) and
> [`../spec/06-header-validation.md`](../spec/06-header-validation.md).**

The originating analysis. It established *what* a consensus-facing proof check must bind, diagnosed
the experimental `HasValidProofOfWork` implementation, and proposed the `WorkRequirements` tuple.
Everything it recommended has either landed or moved to a numbered item.

## The finding, which survives verbatim

> `header.nBits` and `header.nMajorWorkCtxSize` are peer-supplied claims. **Neither is an
> authority.** The target comparison must use `expected.nBits`, and CTAM must run with
> `expected.nMajorWorkCtxSize`.

Its eight-point diagnosis of the old function is also still worth reading as a specimen: it did not
calculate a proof hash, never checked `work_hash <= target`, was named "proof of work" while
validating only difficulty transitions, called itself stateless while depending on ancestor history,
built synthetic block indexes solely because the difficulty functions expect `CBlockIndex` ancestry
— and the P2P caller then passed `min_pow_checked=true` on the strength of it.

## Where the content went

| Was | Now |
|---|---|
| The decision summary and the combined proof invariant | [`../spec/02-work-requirements.md`](../spec/02-work-requirements.md) §1 |
| `WorkRequirements`, and where the expected tuple comes from | [`../spec/02-work-requirements.md`](../spec/02-work-requirements.md) §2; [`../spec/01-retarget-schedule.md`](../spec/01-retarget-schedule.md) |
| Low-level primitive vs. complete header proof; API ownership | [`../spec/02-work-requirements.md`](../spec/02-work-requirements.md) §3 |
| "The CTAM work hash is not `CBlockHeader::GetHash()`" | Overtaken entirely — there is no `GetHash()`. See [`../spec/03-block-identity.md`](../spec/03-block-identity.md) |
| Byte-order caution ("needs a test vector before the shared helper replaces the local comparison") | Acted on. [`../spec/02-work-requirements.md`](../spec/02-work-requirements.md) §4–§5 |
| Anti-DoS semantics; the three preconditions for headers-first sync | [`../spec/07-p2p-headers.md`](../spec/07-p2p-headers.md), [`../analysis/presync.md`](../analysis/presync.md) |
| Multi-header state progression (header 2 needs header 1's state) | Solved by retained lineages: [`../architecture/10-trunk-and-branches.md`](../architecture/10-trunk-and-branches.md) §3 |
| Test migration impact | [`../tests/header-change-playbook-aka-broken-tests.md`](../tests/header-change-playbook-aka-broken-tests.md) |

## The one thing it asked for that was never delivered

`W4` asked this file to record a verdict on whether the CTAM round-trip can be hoisted out of the
`cs_main`-held path at all. **It never did.** That verdict is now
[`../STATUS.md`](../STATUS.md) L-05, and the standing position — it stays, at a real cost, undecided
— is stated in [`../architecture/14-locking.md`](../architecture/14-locking.md) §5.

Note also that nothing here or anywhere else establishes that the round-trip *does* cause observable
contention. That was asserted without measurement and has been retracted.
