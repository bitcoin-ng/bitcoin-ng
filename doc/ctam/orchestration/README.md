# CTAM orchestration use cases

BNG never mutates the CTAM trunk directly. Work accumulates on a **branch** — a sparse overlay
over the trunk that reads fall back through — and a **pop-commit** is the only route by which
anything reaches the trunk. A branch can advance a long way without ever committing, and one
logical operation (a CTA-SHA256 calculation) is a single step along it.

This folder catalogues the orchestrations built on top of that layered model: the sequences BNG
must perform to keep its blockchain, the CTAM trunk state, and the live branches in agreement.
The model itself is described in [`../ctam-branches-vs-trunk.md`](../ctam-branches-vs-trunk.md);
the REST contract is in [`../README.md`](../README.md) and [`../api/`](../api/README.md).

## Naming

Each use case is `OUC-XYZ` — **O**rchestration **U**se **C**ase — and gets its own folder:

```
OUC-XYZ-<slug>/
    README.md    the use case: scenario, steps, and what is unresolved
    tests.md     the tests that cover it, with current status
```

`README.md` describes the orchestration. `tests.md` is kept separate so test status can churn
without touching the description.

## Index

| ID | Use case | In one line | Status |
|---|---|---|---|
| [OUC-001](OUC-001-branch-rewinding/README.md) | Branch rewinding | Validate a peer's block against state `[p-k]`, behind or off the current trunk | Daemon-side complete in CTAM 0.5.0, including mixed-size and replacement reorg; C++ client still on the retired route |
| [OUC-002](OUC-002-branch-fast-forward/README.md) | Branch fast-forward | Catch a cold trunk up to an existing local chain on one branch, one commit | Proposed; today's code loops branch→commit per block |
| [OUC-003](OUC-003-restart-reconciliation/README.md) | Restart reconciliation | Two stores with no shared transaction — diagnose how they diverged, then rewind or replay | BNG orchestration exists but rewind client is stale; CTAM 0.5.0 removes the resize boundary |
| [OUC-004](OUC-004-trunk-commit-impact/README.md) | The impact of a trunk commit | One commit destroys every other branch in the machine — the blast radius the others must tolerate | Behaviour understood; open on staleness signalling |
| [OUC-005](OUC-005-context-resize-and-stale-work/README.md) | Context resize and stale work | Branch-owned logical sizes, prepared resize transitions, and mixed-size rewind | Daemon semantics shipped in CTAM 0.5.0; BNG resize authority/scheduling remains |

For the end-to-end sequences these use cases are cut out of, see
[`../diagrams/lifecycle.md`](../diagrams/lifecycle.md).

The model these rest on is in [`../ctam-branches-vs-trunk.md`](../ctam-branches-vs-trunk.md)
(what the objects are) and [`../state-algebra.md`](../state-algebra.md) (why the operations are
sound, and what they cost). Read the second before changing anything that rewinds.

**Read [OUC-004](OUC-004-trunk-commit-impact/README.md) first if you are new here.** It is the
cross-cutting one: commit is a global event with local-looking syntax, and every other use case
has to answer "what happens if a commit lands while I am mid-sequence" without being able to
prevent one. [OUC-005](OUC-005-context-resize-and-stale-work/README.md) is its counterpart — the
other way work is invalidated machine-wide, and the quieter of the two.

## Considered and rejected

**Reorg adoption** — the headline of
[`reorg-n-ctam-orchestration.md`](../../bng/gip/accepted/GIP-0003-dual-mining-difficulty/reorg-n-ctam-orchestration.md).
Rejected as derivative: it is a rewind to the common ancestor followed by a fast-forward of the
selected chain — OUC-001 then OUC-002, with BNG's chain selection as the ordering constraint. It
belongs as a section in one of those two, not as its own use case.

**Branch pruning and protection** — proposed and withdrawn on 2026-07-23. CTAM 0.5.0 did add
explicit branch release (`DELETE /branches/{key}` and `DELETE /branches`) for abandoned live
work, but not protected branches or retention across commit. The latter does not survive the
lookup model: an orphaned overlay has no surviving base to interpret it against. Recorded in
[OUC-004](OUC-004-trunk-commit-impact/README.md) so it is not re-proposed.
