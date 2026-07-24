1. Open question (iii) was about whether a shrink can split consensus. Partly resolved on
   2026-07-23 by reading CTAM's own `doc/RESIZE.md` and `doc/MINING_OWNERSHIP.md`: resize is a
   deterministic prefix-preserving function and the fill blob is frozen consensus material with a
   pinned hash, so two nodes applying the same resize agree. Note *where* that answer lived — in
   CTAM design notes that are not vendored into `doc/ctam/api/`, which is why it read as
   unspecified from the BNG side. Worth remembering when the next "is this guaranteed anywhere?"
   comes up.

   What replaced it is narrower but real: growth is path-independent, shrink is not, so a replay
   that jumps to the tip's context size instead of stepping through each epoch's diverges once a
   shrink is in the skipped range. That is a client-side rule, and it makes per-step resizing in
   `ReplayAndCommitRun()` load-bearing. It needs a test before it needs a decision.

2. Two call paths contradict each other on who may resize. EnsureContextSize/ReplayAndCommitRun resize whenever the live size differs; impl-branch-managed-mining.md § Step 6 says mining must never silently resize. Both are sensible alone, but together a replay path can resize the machine out from under a mining job that was forbidden from doing it itself.

3. Rewind operands do not survive a resize — CTAM 0.4.0 refuses a rewind whose folded segment
   spans a `context_size` change (`409`). That closes open question (iv) and hands OUC-003 a
   sharper formula for the runway it actually has: `min(rewind_depth, blocks since the last
   resize)`. The residue is scheduling: a resize immediately after a commit leaves zero runway
   until the next block.
