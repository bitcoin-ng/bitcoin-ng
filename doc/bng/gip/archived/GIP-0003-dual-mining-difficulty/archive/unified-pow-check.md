# ARCHIVED — unified proof-of-work check

**Split 2026-08-03. Not normative.**

The design note that collapsed BNG's two independent target comparators into one layered check,
introduced `WorkRequirements`, and carried the digest byte-order bug fix. Its content is now
normative in two places; its §7 tracking list is in `STATUS.md`.

## Where the content went

| Was | Now |
|---|---|
| §1 what was wrong (two comparators, memory bound nowhere near the proof, self-referential proof) | [`../spec/02-work-requirements.md`](../spec/02-work-requirements.md) §1 |
| §2 the three-layer target shape | [`../spec/02-work-requirements.md`](../spec/02-work-requirements.md) §3 |
| §2.1 why the memory check is layer 2, and why none of it is a locking constraint | [`../spec/02-work-requirements.md`](../spec/02-work-requirements.md) §3.1 |
| §3 the byte-order bug and its fix, both sides | [`../spec/02-work-requirements.md`](../spec/02-work-requirements.md) §4 |
| §4 the three secondary behaviour changes | [`../spec/02-work-requirements.md`](../spec/02-work-requirements.md) §6 |
| §5 test requirements and the four vectors | [`../spec/02-work-requirements.md`](../spec/02-work-requirements.md) §5, tracked as `STATUS.md` H-02 |
| §6 what this does *not* close — the three-gate DoS question | [`../spec/07-p2p-headers.md`](../spec/07-p2p-headers.md), [`../analysis/presync.md`](../analysis/presync.md) |
| §6.1 branch-period constancy and the prefilter eligibility test | [`../spec/01-retarget-schedule.md`](../spec/01-retarget-schedule.md) §6, [`../spec/07-p2p-headers.md`](../spec/07-p2p-headers.md) |
| §7 work items, Phases 1–3 | [`../STATUS.md`](../STATUS.md) C-03, H-02, H-03, P-08 |

## One thing worth carrying forward verbatim

The note declared itself *"the single tracking home for the PoW-unification activity"* and asked
that progress be recorded there rather than in a separate list. Three more lists appeared anyway.
That is the direct reason [`../STATUS.md`](../STATUS.md) forbids checkboxes everywhere else rather
than merely designating a preferred home.
