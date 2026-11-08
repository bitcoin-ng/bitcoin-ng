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
   iv.  Discard validation-only work either way. If BNG later adopts the block, use a separate
        trunk transition: pure-pop then replay, or commit a mutated rewind branch as a
        replacement tip.

**CTAM 0.5.0 implements the daemon primitives for this.** Branch rewind materialises the
historical state, including its context size, without moving trunk. A later untouched commit is a
pure pop; a mutated rewind branch committed with replacement height/hash performs a rewindable
replacement reorg. The blocker recorded here previously — bug B2 in
[`broken_tests.md`](../../../gip/archived/GIP-0003-dual-mining-difficulty/tests/header-change-playbook-aka-broken-tests.md) — is now entirely in BNG orchestration.

## The call sequence

```text
GET  /status                       -> live labelled tip, pending state, rewind_usable_depth
BNG ancestry                       -> tip and target checkpoint context sizes
POST /branches                     -> { "new_branch_key": R }
                                      include expect_height + expect_block_hash
POST /branches/R/rewind            -> { tip height/hash/context_size,
                                        target height/hash/context_size,
                                        num_of_commits: k }
POST /crypto/cta_sha256            -> clone_from: R, keep_branch: false
                                      compare digest_hex against the header's claimed CTA hash
DELETE /branches/R                 -> release the historical working branch
```

Validation alone never commits — that is the general rule in [`../../README.md`](../../README.md),
and rewind does not weaken it. `DELETE` is cleanup, not rollback: the rewind and validation work
never touched shared state.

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

Only after BNG selects does anything commit. CTAM 0.5.0 offers two adoption shapes:

1. commit the untouched rewind branch without metadata, then replay and checkpoint the selected
   headers oldest-first; or
2. carry selected work on a clone of the rewind branch and commit it with replacement-tip
   metadata, atomically removing the old suffix and adding a rewindable replacement operand.

The first keeps the existing one-commit-per-block model. The second avoids exposing the common
ancestor as an intermediate trunk, but a multi-block replacement committed once becomes one
rewind operand. BNG must preserve whatever per-block disconnect granularity it requires.

## Where it can still refuse

The rewind is validated before anything is allocated. A caller must be ready for:

| Status | Cause | BNG's move |
|---|---|---|
| 404 | `rewind_usable_depth < k` — the jump is past retained usable history | Fall back to reset + replay ([OUC-003](../OUC-003-restart-reconciliation/README.md)) |
| 409 | live tip ≠ the `tip_*` the caller asserted | Re-read `/status`; a commit landed underneath. Recompute `k` and retry |
| 409 | the retained journal does not chain to the target | The journal was cleared or is from another lineage; reset + replay |
| 409 | tip or target context-size assertion disagrees with reconstructed history | Recompute from BNG difficulty ancestry; do not accept CTAM's state under the wrong size |
| 409 | target branch is orphaned or non-empty | Caller bug: rewind wants a *fresh* branch |
| 409 `reorg-metadata-required` | dirty rewind commit omitted replacement identity | Supply the adopted replacement tip, or discard and rebuild a pure-pop flow |
| 409 `mining-job-running` (on commit) | a mining job is running | Stop the job, wait for terminal state, then commit |
| 422 | one of `back_to_height` / `back_to_block_hash` is null and the other is not | `S0` is named by *both* being null (0.7.2); anything else is a height/hash target |
| 409 | `S0` was requested but its operand has been evicted by `rewind_history_depth` | `rewind_can_reach_s0` was already `false`; reset + replay |

The second row is the normal case, not an edge case: a commit elsewhere destroys the branch and
shifts `k` by one ([OUC-004](../OUC-004-trunk-commit-impact/README.md)). Asserting `tip_*` is what
turns that race into a clean `409` instead of a silently wrong-depth answer.

## State on the BNG side — landed

The client port is complete. `CtamRestClient::Rewind()`
([`ctam_client.cpp:868`](../../../../src/crypto/ctam_client.cpp)) is the three-call sequence —
`CreateBranch`, `RewindBranch`, `CommitBranch` — sending `tip_context_size` and
`back_to_context_size`, parsing the returned historical size, and raising typed
`CtamRestError`s carrying the daemon's stable problem `code`.

Callers:

| Site | Use |
|---|---|
| [`ctam_sync.cpp:146`](../../../../src/node/ctam_sync.cpp) | startup alignment when CTAM is ahead of the BNG tip |
| [`ctam_sync.cpp:306`](../../../../src/node/ctam_sync.cpp) | `RewindDisconnectedBlock()`, the steady-state single-block disconnect |
| [`ctam_sync.cpp:361`](../../../../src/node/ctam_sync.cpp) | `CommitReorgPivot()` — dirty rewind, then a replacement commit at the first adopted block |
| [`ctam_miner.cpp:646`](../../../../src/node/ctam_miner.cpp) | `VerifyHeaderOnce()` — the non-mutating stateful verifier this use case existed to enable |

Every one of them plans against `/status.rewind_usable_depth` rather than a configured depth,
which is why raising `rewind_history_depth` to 288 in CTAM 0.6.0 needed no BNG change.

The verifier is the interesting caller: it covers both shapes this page distinguishes. *Behind
the trunk* is a straight `RewindBranch` to the parent's checkpoint. *Off the trunk* is
`LastCommonAncestor()`, a rewind to it, then uncommitted forward replay of the competing lineage
on that same branch — exactly the composition argued for below, not a second daemon capability.
See [`../../integration.md`](../../integration.md) for the full route table.

## See also

- [`../../state-algebra.md`](../../state-algebra.md) — why rewind is sound and what it costs
- [`../../ctam-branches-vs-trunk.md`](../../ctam-branches-vs-trunk.md) — the layered model
- [`../../api/04-branches.md`](../../api/04-branches.md) — the endpoint reference
- [`tests.md`](tests.md) — coverage and current status
- [`../OUC-002-branch-fast-forward/README.md`](../OUC-002-branch-fast-forward/README.md) — the
  forward counterpart
