# OUC-005 — open BNG questions after CTAM 0.5.0

CTAM 0.5.0 closes the former daemon questions: branches retain their logical view across resize,
rewind crosses context-size changes, pending transitions survive restart, and resize is rejected
while mining runs.

The remaining questions belong to BNG:

1. Does an epoch transition wait for a running mining job to finish, or stop it and retry the
   resize after the worker reaches a terminal state?
2. Which component owns the transition and lock ordering so replay, connection, and mining
   cannot each independently decide to resize?
3. How does the client surface `rewind_usable_depth` exhaustion and deterministically select
   reset plus epoch-by-epoch replay?
4. Should every trunk-derived hashing request send CTAM 0.5.0's paired
   `expect_height` / `expect_block_hash` precondition immediately, or only after the node-scoped
   client and lock-discipline work lands?
