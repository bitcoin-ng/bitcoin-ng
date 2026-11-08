# Test run reports

One file per run, named `YYYY-MM-DD-HHMM-<suite>.md` after the minute the run
started, where the suite is `unit` or `functional`. The run's per-test table
is beside it in `data/` under the same name with `.tsv`, written by
`../tools/run.sh`; the next run compares against it. Raw logs are not kept in
the tree; the report names where they were.

## Format

```markdown
# <suite> run, <YYYY-MM-DD HH:MM>

| | |
| --- | --- |
| BNG | <commit>, plus the working-tree changes listed under "What changed" |
| ctam | <commit> on <branch>, binary <path>, version <ctam --version> |
| Command | <the command, as typed> |
| Duration | <seconds> |
| Data | [data/<name>.tsv](data/<name>.tsv) |

## Result

<one sentence: how many pass of how many, and against the previous run>

<the tables `overview.py stats` prints: status, theme, error class, and
what changed against the previous run>

## What changed before this run

<the edits made since the previous run, each with the root cause it addresses>

## What went wrong

<each failing group: its class, its root cause in ../causes.md, the tests in
it, and the evidence (one signature line, not a log)>

## Next

<what the next iteration does, cheapest first>
```

A run that never reaches a test, such as a functional run whose cache cannot be
built, still gets a report: its result is "blocked", and "What went wrong" says
by what.
