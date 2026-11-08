# Status

`doc/status/` is BNG's **audit layer**: findings about the knowledge base
itself rather than about BNG. It is descriptive, not normative; nothing here
declares a decision. A decision belongs in a GIP under `doc/gip/`, a small one
in `doc/memory/`, and the work that carries a decision out, or any other open
topic, in `doc/issues/`.

| File | Scope |
| --- | --- |
| [kanban-status.hmd](kanban-status.hmd) | Every issue under `doc/issues/` by lane, read from its `Status:` line, and the archive |
| [GIP-status.hmd](GIP-status.hmd) | Every GIP under `doc/gip/`, read from its README's `**Status**:` line |
| [inconsistencies.md](inconsistencies.md) | Contradictions and stale claims across `doc/**`, addressed as `INC-NN` |

The `.hmd` pages compute their tables with HQL cells over the cards of the
vault, which is `doc/` (marked by `doc/.hmd/`), and keep each output below its
cell. Nothing in them is edited by hand. Refresh them from the repository root
after a change to an issue or a GIP:

```sh
hql render --in-place --emit after doc/status/*.hmd
```

Findings carry stable identifiers so a commit, an issue or a GIP can point at
one without restating it. A finding is removed when the contradiction is gone,
and its identifier is not reused.
