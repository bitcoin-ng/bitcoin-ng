# Kanban board

`doc/issues/` is BNG's active-work layer: a **Kanban board** of numbered
**issues**, and the one place open work is tracked. Decisions are GIPs under
[`doc/gip/`](../gip/README.md); the work that carries a decision out, and
every other open topic, is an issue here. No other document keeps a list of
work items, a `STATUS.md`, or a table of item ids with a state column.

Each issue is one flat Markdown file named `NNNN-slug.md`, one topic per file.
The folder stays flat, with no per-topic or per-GIP subfolders, except
`archive/`, which holds finished issues.

## The index is `kanban.yaml`

The board's index is [`kanban.yaml`](kanban.yaml). It is a YAML `board`
mapping: `title` and `description` name it, `columns` declares the swimlanes
in flow order, `last_id` tracks the highest issue number assigned, and `items`
maps each column to an ordered list of issue cards, highest priority first.
Each card carries `id`, `title` and `file`; the `id` is quoted so leading zeros
survive. A card's column mirrors the `Status:` line inside its issue file,
whose first word is the column.

## An issue

An issue file says what the work is: its `Status:` line, a `GIP:` line when it
belongs to one, a `Related:` line, then what was seen, the steps, and when it
is done. A brief for an agent lives beside it as `NNNN-slug.prompt.md`.

## Columns

Top to bottom is the flow of work:

- **backlog** — captured, not yet scheduled.
- **todo** — ready to pick up.
- **doing** — in progress.
- **blocked** — waiting on a decision, on another issue, or on ctam.
- **done** — resolved; archive it.

## Archiving

When an issue is done, move its file, and its `.prompt.md` if it has one, to
`archive/`, and delete its card from `kanban.yaml`. Its `Status:` line stays
`done`, and its number is not reused. Record what landed in the GIP's
`ChangeLog.md`. Links to the issue follow it into `archive/`.

The archive is counted and listed in
[the Kanban status](../status/kanban-status.hmd).
