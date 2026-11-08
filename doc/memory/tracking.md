# Open work is tracked on the Kanban board only — 2026-11-08

Every piece of open work in BNG is an issue card on
[`doc/issues/kanban.yaml`](../issues/kanban.yaml), one file per topic,
in the format of [its README](../issues/README.md). Every decision is a GIP
under `doc/gip/`. There is nothing else.

Not allowed anywhere else in `doc/**`: work plans with item ids and a state
column, `STATUS.md` files of open work, "open work", "to do" or "next steps"
lists, per-GIP task folders or boards, or checkbox lists of pending work. When
one is found, turn each open topic into an issue, record what is done in the
GIP's `ChangeLog.md`, and delete the list.

A test report may say what its run found; anything still to do from it becomes
an issue. `doc/status/` reads the board and the GIPs and is never edited
by hand.
