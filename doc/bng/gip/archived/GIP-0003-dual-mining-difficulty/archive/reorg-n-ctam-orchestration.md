# ARCHIVED — CTAM state orchestration: verify-and-advance, fast-forward, reorg alignment

**Superseded 2026-08-03. Not normative.**

> **Current: [`../architecture/12-orchestration.md`](../architecture/12-orchestration.md).**

The 2026-07-20 design record for the orchestration layer. It carried `Status: not implemented` for
its entire life, including for the eight months after the layer was built — it was flagged as stale
twice, in two separate tracking lists, and corrected in neither. That is the single clearest example
of the drift the 2026-08-03 restructure exists to stop.

## What it got right, and what was withdrawn

**Right, and still the shape of the code:** the trunk must correspond exactly to the BNG chain prefix
a node is extending; one replacement commit consumes a reorg's disconnected suffix plus the first
adopted block; deep rewinds past the runway fall back to reset and ordered replay; a failed mutation
marks derived state dirty and is repaired from the active tip rather than compounded.

**Withdrawn:** its §"Wiring" proposed inline trunk writes in `ConnectTip` / `DisconnectTip`. That
puts a blocking REST round-trip under `cs_main` once per connected block, and makes a daemon hiccup a
candidate reason to fail block connection — promoting a derived cache to a consensus liveness
dependency. The asynchronous validation-interface hook stays. See
[`../rationale/decisions.md`](../rationale/decisions.md) (D3) and
[`../architecture/11-write-discipline.md`](../architecture/11-write-discipline.md).

**Overtaken:** its §"On VerifyAndCommit" predates branch rewind. Verification never commits, never
resizes, and never requires the trunk to sit anywhere in particular.

## Where the content went

| Was | Now |
|---|---|
| Trunk/tip correspondence, connect, disconnect, reorg pivot | [`../architecture/12-orchestration.md`](../architecture/12-orchestration.md) §2, §4 |
| Epoch boundaries and resize ordering | [`../architecture/12-orchestration.md`](../architecture/12-orchestration.md) §5–§6; [`../architecture/10-trunk-and-branches.md`](../architecture/10-trunk-and-branches.md) §5 |
| Fast-forward and reachability | [`../architecture/10-trunk-and-branches.md`](../architecture/10-trunk-and-branches.md) §3; [`../analysis/ctam-overlay-reachability.md`](../analysis/ctam-overlay-reachability.md) |
| The numbered acceptance record | [`reorg-todo.md`](reorg-todo.md), items 1–36 |
