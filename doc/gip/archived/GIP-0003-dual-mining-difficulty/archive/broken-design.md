# ARCHIVED — "broken design" scratch list

**Superseded 2026-08-03. Not normative.** Formerly `broken_design.md` at the repository root.

A working list of four design concerns raised during GIP-0003. All four are now either closed or
owned by a specific document; none of it was a place where a decision was recorded, so nothing is
lost by retiring it.

| Was | Verdict | Now |
|---|---|---|
| **§1 Broken locks** — hashing holds `cs_main` across N blocking round-trips while the destructive commit holds it for two instructions; the CTAM call inherited the lock by position, not by requirement | Real, and correctly diagnosed. Not fixable by "just remove the lock": the retained-branch cache is exactly what a commit destroys, and `cs_main` is acting as the gate protecting it; the off-tip path genuinely interleaves block-index reads with round-trips | [`../architecture/14-locking.md`](../architecture/14-locking.md); [`../STATUS.md`](../STATUS.md) L-05, L-07 |
| **§2 Missing `doc/ctam/`** | Closed — written | `doc/ctam/`; its vocabulary is summarised in [`../architecture/10-trunk-and-branches.md`](../architecture/10-trunk-and-branches.md) §1 |
| **§3 Confusion around `CheckProofOfWork` called by `HasValidProofOfWork`** | Resolved for the layering; the three-gate anti-DoS question remains open on its own terms | [`../spec/02-work-requirements.md`](../spec/02-work-requirements.md), [`../spec/07-p2p-headers.md`](../spec/07-p2p-headers.md) |
| **§4 Confused identity hash vs. PoW hash** | Resolved by deleting the identity hash outright. Its specific complaint — `VerifyHeader` demanding the trunk sit exactly at `pindexPrev`, so every non-tip-extending header returned `high-hash` → `Misbehaving` — is gone: verification is branch-based and returns *cannot tell* | [`../spec/03-block-identity.md`](../spec/03-block-identity.md), [`../architecture/11-write-discipline.md`](../architecture/11-write-discipline.md) |

## Why it is not replaced by an equivalent

It was a fifteenth parallel tracker, at the repository root, indexed from nowhere. Design concerns
now go to the owning `spec/` or `architecture/` document if they change a rule, and to
[`../STATUS.md`](../STATUS.md) with an id if they are work.
