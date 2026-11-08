# ARCHIVED — identity hash vs. PoW hash

**Retired 2026-08-03. Not normative. Do not cite this file.**

> **The current rule is [`../spec/03-block-identity.md`](../spec/03-block-identity.md).**

This document went through a complete reversal, and its own final revision was still being cited as
an authority by four live documents while marked retired. It is truncated here so that cannot happen
again. Full text: `git log --follow` this path.

## What it argued, in order

1. **First position (superseded).** BNG has two hashes: `CBlockHeader::GetHash()` is the block's
   identity, the CTA-SHA256 digest is its proof, and the two must be carefully kept apart at every
   call site. This generated six standing risks, four of them high and open.
2. **Second position (adopted, and now the rule).** Those were not six bugs. They were one bug
   restated six times:

   > Bitcoin Core's entire admission, relay and anti-DoS design rests on the property that **you
   > cannot name a block without having done its work.** BNG broke that property and then tried to
   > re-establish it by auditing every inherited call site.

   That audit is unbounded — every `min_pow_checked=true`, every "already known header" shortcut,
   every compact-block fast path, every future backport is a fresh chance to reintroduce the same
   class of bug, because upstream code is *written* against the invariant that was removed. So
   `CBlockHeader::GetHash()` was deleted and a block id *is* its proof-of-work digest. Under that
   rule an unverified header is not a block with a pending check; it is a **nameless byte string**,
   and the audit is replaced by a type-level fact.

The cost, stated at the time and still accurate: identity stops being locally computable. Naming a
block requires the parent's CTAM state, therefore the parent, therefore ancestry back to genesis.

## Where the content went

| Was | Now |
|---|---|
| §1 the decision; §2 what a block id is | [`../spec/03-block-identity.md`](../spec/03-block-identity.md) §1 |
| §1.1 why the old split was wrong | [`../rationale/decisions.md`](../rationale/decisions.md), and summarised above |
| §1.2 what it costs; the downstream consequences | [`../README.md`](../README.md) — the cascade, step 3 |
| The call-site classification | [`../spec/03-block-identity.md`](../spec/03-block-identity.md) §4–§5 |
| Where SHA256d stays | [`../spec/03-block-identity.md`](../spec/03-block-identity.md) §6 |

## A correction owed to documents that still cite this file

Several notes cite it for the claim *"the header's SHA256d hash is its identity, not its proof"*.
**That sentence belongs to the first position and is now false.** A header has no SHA256d identity.
What exists is `GetHeaderPreimageId()` — a strictly local dedupe key over the header bytes that
never reaches disk, the wire, or a consensus map. Cite
[`../spec/03-block-identity.md`](../spec/03-block-identity.md) §4 Group P instead.
