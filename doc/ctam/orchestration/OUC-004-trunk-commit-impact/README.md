# OUC-004 — the impact of a trunk commit

Commit is the only mutation, and it is not a local event. **One commit destroys every other
branch in the machine.** Not "makes them uncommittable" — destroys the meaning of their contents.
Every orchestration in this folder has to be written knowing that, and none of them can prevent
one from landing mid-sequence.

This use case exists to state how far that blast radius reaches, because it is easy to
underestimate from the caller's side: the syntax is a single `POST /branches/{key}/commit` on one
branch key, and it looks local.

## Three commit outcomes, one blast radius

CTAM 0.5.0 has two rewind-aware commit shapes in addition to ordinary forward commit:

- an untouched rewind branch committed without metadata performs a pure pop;
- a mutated rewind branch committed with replacement height/hash removes the old suffix and
  appends a rewindable replacement operand.

Everything on this page applies to all three outcomes: each changes the trunk and clears the
registry. Both rewind-aware forms are rejected with `409 mining-job-running`; ordinary commit is
not.

## What commit does

Per [`../../README.md`](../../README.md):

1. folds the committed branch's overlay into the trunk;
2. promotes its context seed and chains a new `trunk_hash` from the previous one and a digest of
   the committed delta;
3. records the supplied BNG height/hash as the trunk's checkpoint;
4. adds one bounded rewind operand — **only** when checkpoint metadata was supplied;
5. clears the entire branch registry;
6. attempts to persist the resulting checkpoint.

Step 2 is the one with reach, and step 5 is its honest consequence.

## Why the invalidation is total

Commit requires `parent_trunk_hash == trunk_hash`, so advancing `trunk_hash` orphans every branch
forked from the old generation at once. Since CTAM 0.7.0 that advance is unconditional — even a
commit carrying no BNG checkpoint metadata moves the hash, because it moved trunk bits — so the
orphaning is total in every commit form, not only the checkpointed one. But the lineage rule is not the deep reason — the two-layer
lookup model is:

> B's sparse entries describe differences relative to trunk T. After A changes the shared backing
> table, applying B's L1 overlay over the new trunk A would no longer reconstruct the state B was
> calculated against.
>
> — [`../../README.md`](../../README.md)

So an orphaned branch is not work that merely cannot be adopted. It is an overlay with no
surviving base to interpret it against. Its `cxor_count` and accumulated differences describe a
state that no longer exists anywhere in the machine. There is nothing to read and nothing to
re-base — the documented remedy is that "the losing caller must re-fork and replay against the
new trunk", i.e. do it again from scratch.

**This is why CTAM clearing the whole registry on commit is right, not a shortcut.**
Retaining orphans would preserve bytes that can no longer be interpreted. An earlier draft of
this use case proposed marking-and-retaining with a client-driven prune call; it was withdrawn
once the semantics above were read properly. Keeping the branch buys nothing, and the API surface
it would need — prune calls, protection flags, retention policy — would all be machinery for
managing garbage.

## What this costs each use case

| Use case | What a commit elsewhere does to it |
|---|---|
| [OUC-001](../OUC-001-branch-rewinding/README.md) — rewinding | Any validation branch in flight is destroyed and the work must be redone against the new generation. A rewind branch at `[p-k]` goes with it, and `k` shifts by one. Validation racing a commit is the normal case, not an edge case — which is why the rewind request asserts `tip_*` and gets a clean `409` instead of a silently wrong depth. |
| [OUC-002](../OUC-002-branch-fast-forward/README.md) — fast-forward | Step 5 is exactly what forces today's branch→commit→branch loop: after each commit there is no branch left to keep hashing on. Step 4 also means each intermediate commit spends one of the 16 rewind-operand slots. |
| OUC-003 — restart reconciliation | Commits are what *create* the rewind operands recovery depends on. A commit without `bng_height` + `bng_block_hash` clears the rewind stack outright, downgrading the next restart from a bounded rewind to `AdminReset` + full replay. |
| OUC-005 — resize and mixed-size history | Commit invalidates by generation. Resize no longer invalidates an existing branch: CTAM 0.5.0 preserves its branch-owned logical size and effective view. Both still take the machine write lock. |

## What remains genuinely open

Accepting that the branch should die does not fully settle **how its owner finds out**. CTAM
0.5.0 adds paired `expect_height` / `expect_block_hash` preconditions to branch creation and
hashing paths and stable problem `code` fields, so races are fail-closed when clients use them.
The BNG client does not send these fields yet.

i.   **Mining is the case that hurts.** `POST /mining` starts an asynchronous job and CTAM owns
     the candidate branch for its lifetime. An ordinary block-connect commit on another code path
     destroys that branch mid-search. The rules in
     [`impl-branch-managed-mining.md`](../../../bng/gip/GIP-0004-ctam-rest-mining-interface/impl-branch-managed-mining.md)
     § Branch Rule already say stopped, failed, stale and exhausted jobs must not commit — but
     they do not say how a job *becomes* known-stale to BNG.

     Note this is a **job-status** question, not a branch-retention one. `GET /mining/{job_id}`
     can report a job as stale without its branch surviving. That is the right place for the
     signal, and it needs none of the withdrawn retention machinery.

ii.  **Whether anything should ever be protected from a commit.** The rewind branch of
     [OUC-001](../OUC-001-branch-rewinding/README.md) is the only candidate worth arguing about,
     since it is created deliberately detached. The argument against is the same as above, and
     CTAM 0.5.0's implementation makes it concrete: a rewound branch's overlay is a set of literal
     *negations of the live trunk's bits*, so it is meaningless against any other generation —
     more tightly coupled to the trunk it was built from than an ordinary branch, not less.
     Recorded here as considered and rejected, so it does not get re-proposed.

     The cost of losing one is also low, which is the other half of the argument: rebuilding is
     three calls and no CXOR, and the journal was never consumed, so the operand is still there
     to fold again.

iii. **Whether preconditions are sufficient.** They catch a stale tip at each participating
     request boundary but do not make a multi-call sequence atomic. Every use case still has to
     answer "what if a commit lands after this call", normally by releasing/rebuilding work.
     Whether BNG also serializes longer sequences is unmeasured.

## See also

- [`tests.md`](tests.md) — coverage and current status
- [`../../ctam-branches-vs-trunk.md`](../../ctam-branches-vs-trunk.md) — the two-layer lookup
  model this all follows from
