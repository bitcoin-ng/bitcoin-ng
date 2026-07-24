# OUC-001 — branch rewinding

Validate blocks received from peers. Original Bitcoin Core would pre-filter such a block just by
`header.nBits` and `GetHash()`. That is not enough for CTAM: `GetHash()` becomes
`GetIdentityHash()`, the usual SHA256, while BNG's proof-of-work is `cta_sha256` and needs the
CTAM server to validate the block. The story goes like this:

a. The node receives a block from a peer over the network. The node checks if the block is
   already in its local chain. If it is, the node ignores the block. If it is not, the node
   requests the block from the peer and adds it to its local chain.

b. The node validates the block by computing the `cta_sha256` hash, aka `GetCtaHash()`.

c. This results in additional orchestration steps, as the hash is stateful and prefix sensitive.
   Hence the node must coordinate with the CTAM server to validate the block on the correct
   previous state `[p-k]`, where `p` is the current block tip / corresponding trunk state and `k`
   is the depth. All interaction and mutations on CTAM are done via branches. To get the correct
   CTAM branch, we need to:

   i.   Create a new branch on the CTAM server, based on the current block tip / corresponding
        trunk state `[p]`.
   ii.  Rewind the CTA branch state to `[p-k]` height.
   iii. Compute the `cta_sha256` hash, aka `GetCtaHash()`, on CTA branch `[p-k]` by sending the
        block header as argument.
   iv.  If the hash is correct and we accept the block, then pop-commit the branch to the trunk.
        Otherwise, reject the block and discard the branch.

**CTAM 0.4.0 implements exactly this.** The API that step (ii) needed now exists as
`POST /branches/{key}/rewind`, and step (iv)'s pop-commit is the ordinary commit route taking pop
mode from the branch's rewind provenance. The blocker recorded here previously — bug B2 in
[`broken_tests.md`](../../../../broken_tests.md) — is a daemon-side blocker no longer.

## The call sequence

```text
GET  /status                       -> tip_height, tip_block_hash, context_size
GET  /admin/state                  -> rewind_depth      (is the jump within the runway?)
POST /branches                     -> { "new_branch_key": R }
POST /branches/R/rewind            -> { tip_*, back_to_*, num_of_commits: k }
POST /crypto/cta_sha256            -> clone_from: R, keep_branch: false
                                      compare digest_hex against the header's claimed CTA hash
   reject  -> nothing to undo; the branch mutated no shared state
   accept  -> POST /branches/R/commit      (pop mode; trunk moves back to [p-k])
```

Step (iv) is only reached when BNG has *decided*. Validation alone never commits — that is the
general rule in [`../../README.md`](../../README.md), and rewind does not weaken it: a rewound
branch that is never committed leaves the machine bit-for-bit as it was.

## What the rewind actually costs

Cheap and non-destructive, which is what makes this shape viable at all:

- **The trunk is not touched.** Neither is the journal, so `rewind_depth` is unchanged and
  several rewound branches can coexist at different depths.
- **No mining interlock.** The rewind runs concurrently with a mining job. The *commit* does not —
  it returns `409` while a job runs, so the interlock moved to step (iv).
- **No CXOR and no inverse transform.** The overlay is a symmetric difference of the k retained
  operands, computed by pure LIFO value manipulation. Cost is `overlay_entries` in the response,
  independent of `context_size`.

See [`../../state-algebra.md`](../../state-algebra.md) for why this is sound. Two traps from
there are worth repeating because they produce *plausible* wrong answers rather than errors:
cloning a journaled branch yields an inert view of the live trunk, not history; and the folded
diff is a symmetric difference, never a union.

## Behind the trunk vs. off the trunk

Rewind walks the **journal**, which is the committed history of the active chain. So it can only
reach states BNG once committed — it materialises `[p-k]`, never a side-chain tip. That looks like
a limitation for the case [`tests.md`](tests.md) flags (`rpc_getchaintips`: nodes partition, each
mines its own fork, then reconnect), where the state needed is not an ancestor of the trunk at all.

It is not a missing capability, it is a composition:

```text
rewind branch R to the last common ancestor          <- this use case
then replay the side chain's headers on R, oldest-first, keep_branch=true
                                                     <- OUC-002's mechanism, uncommitted
```

The branch carries `last_ctx_seed` and its overlay forward across those calls, so the lineage
chains exactly as the blocks do. Nothing is committed, so the machine is unchanged whichever way
the comparison goes — which is the right shape, because at this point BNG has not chosen yet.

Only after BNG selects does anything commit, and then adoption is the same two moves in the same
order: pop-commit back to the common ancestor, then commit the selected headers oldest-first. That
is why reorg adoption is not its own use case ([`../README.md`](../README.md), *Considered and
rejected*) — it is OUC-001 followed by OUC-002, with BNG's chain selection as the ordering
constraint.

## Where it can still refuse

The rewind is validated before anything is allocated. A caller must be ready for:

| Status | Cause | BNG's move |
|---|---|---|
| 404 | `rewind_depth < k` — the jump is past the retained runway | Fall back to reset + replay ([OUC-003](../OUC-003-restart-reconciliation/README.md)) |
| 409 | live tip ≠ the `tip_*` the caller asserted | Re-read `/status`; a commit landed underneath. Recompute `k` and retry |
| 409 | the retained journal does not chain to the target | The journal was cleared or is from another lineage; reset + replay |
| 409 | a folded entry's `context_size` ≠ the live one | An epoch boundary is inside the segment ([OUC-005](../OUC-005-context-resize-and-stale-work/README.md)) |
| 409 | target branch is orphaned or non-empty | Caller bug: rewind wants a *fresh* branch |
| 409 (on commit) | a mining job is running | Stop the job, then commit; the rewound branch survives |

The second row is the normal case, not an edge case: a commit elsewhere destroys the branch and
shifts `k` by one ([OUC-004](../OUC-004-trunk-commit-impact/README.md)). Asserting `tip_*` is what
turns that race into a clean `409` instead of a silently wrong-depth answer.

## Still to do on the BNG side

The daemon is ready; the C++ client is not. `CtamRestClient::Rewind()` still posts to the retired
`admin/trunk/rewind` ([`ctam_client.cpp:686`](../../../../src/crypto/ctam_client.cpp)), called
from [`ctam_sync.cpp:108`](../../../../src/node/ctam_sync.cpp) and `:206`. Against a 0.4.0 daemon
those calls 404. Porting them is the prerequisite for everything above, and it is a mechanical
change with one design consequence worth noting: the client gains a *validation* capability it did
not have, because rewinding to `[p-k]` without moving the trunk is exactly the stateful verifier
that [`../../integration.md`](../../integration.md) records as missing.

## See also

- [`../../state-algebra.md`](../../state-algebra.md) — why rewind is sound and what it costs
- [`../../ctam-branches-vs-trunk.md`](../../ctam-branches-vs-trunk.md) — the layered model
- [`../../api/04-branches.md`](../../api/04-branches.md) — the endpoint reference
- [`tests.md`](tests.md) — coverage and current status
- [`../OUC-002-branch-fast-forward/README.md`](../OUC-002-branch-fast-forward/README.md) — the
  forward counterpart
