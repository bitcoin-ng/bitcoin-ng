# OUC-004 — tests

Nothing covers this today. These are specifications rather than a triage list: the blast radius
of a commit is currently asserted by documentation only.

## Blast radius

- [ ] A commit destroys unrelated branches: open branch X, commit branch Y, assert X is gone and
      `branch_count` reflects it. This pins the clearing behaviour as intended rather than
      incidental, which is the whole premise of [`README.md`](README.md).
- [ ] A commit invalidates a branch forked from the old generation even if the registry somehow
      retained it — the lineage rule (`parent_trunk_hash == trunk_hash`) enforced independently of
      clearing. Since CTAM 0.7.0 this is a single hash comparison; assert it also holds after an
      *uncheckpointed* commit, which likewise advances `trunk_hash`.
- [ ] Rewind-operand accounting: N commits *with* checkpoint metadata leave N operands (capped at
      `rewind_history_depth`); one commit *without* it clears the stack. The second half is the
      restart-recovery cliff described in the OUC-003 row.

## Racing a commit

- [ ] Validation mid-sequence: begin a multi-header replay on a branch, land a commit from
      another path partway through, assert the replay fails cleanly and is restartable rather
      than producing a wrong digest. Silent wrongness here is the dangerous outcome.
- [ ] Mining mid-search: start a mining job, connect a block on another path, assert the job
      reports itself stale via `GET /mining/{job_id}` and never commits. This is open question
      (i) — the test is writable now and would show whether the signal exists at all.

## Rate

- [ ] How often does a commit actually land inside another use case's sequence, at realistic
      block rates? Open question (iii) is unmeasured, and the answer decides whether "start over"
      is a sufficient policy or whether BNG must serialise at the orchestration layer.
