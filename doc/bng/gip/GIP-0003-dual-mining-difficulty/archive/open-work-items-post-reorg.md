# ARCHIVED — still-open work items, post reorg

**Folded into [`../STATUS.md`](../STATUS.md) on 2026-08-03. Not normative.**

A 2026-07-29 source-level audit that re-checked `W1`–`W10` of the trunk-write-discipline list against
the tree, because *that* list's own status claims had drifted. It is itself now folded into the
single tracker — which is the point: this file existed only because a work list went stale, and
replacing it with another work list was never going to converge.

## Where each item went

| Item | Verdict at audit | Now |
|---|---|---|
| `W1` no trunk writes in verification | 2 of 3; one deletion target deliberately retained | [`../STATUS.md`](../STATUS.md) O-01 |
| `W2` branch-based verification | landed, all three gap rows tested | closed → [`../ChangeLog.md`](../ChangeLog.md) |
| `W3` one client per node | landed | closed |
| `W4` bound the round-trip under `cs_main` | mechanics landed, **decision not** | [`../STATUS.md`](../STATUS.md) L-05 |
| `W5` exactly one trunk writer | invariant holds; comment and route test absent | [`../STATUS.md`](../STATUS.md) O-02 |
| `W6` ordered transition intent queue | **UNVERIFIED** — no queue found by grep | [`../STATUS.md`](../STATUS.md) O-03 |
| `W7` producer barrier | landed at all three entry points | closed |
| `W8` repair, not prevention | partly evidenced | closed; runtime behaviour, not source-auditable |
| `W9` invariant tests | (a) (b) landed; (c) (d) not found | [`../STATUS.md`](../STATUS.md) O-04, O-05 |
| `W10` documentation truth-up | in progress | superseded by the 2026-08-03 restructure |

## Its method note, which is worth keeping

> This is a source-level audit — call-site greps and reading the enclosing functions. Nothing here
> was built or executed, so "landed" means *the code and its tests are present and say so*, not
> *observed passing*. Items that could not be settled by reading are marked **UNVERIFIED** rather
> than guessed either way. Two claims made earlier on the strength of a lock annotation alone turned
> out to be over-broad; that is why the evidence column exists.

That standard — unverified rather than guessed, and an evidence column — carries forward into
`STATUS.md`.

## One finding it made that outlived it

`broken_tests.md` group 3 (RPC calls exceeding the 30 s timeout) had **no established cause**, and
was not a GIP-0003 item. The available evidence pointed at machine load from a 4-job run that
OOM-ed 24 GB. It should not be cited as evidence that the `cs_main` round-trip is costly; that is
`L-07`.
