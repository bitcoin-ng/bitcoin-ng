# Still-open work items, post reorg

Audit record, 2026-07-29. Re-checks `W1`–`W10` of
[`trunk-write-discipline.md`](trunk-write-discipline.md) against the tree as it
now stands, because that document's own status claims have drifted: its §3
deletion table lists code that is already gone, and its §6 ordering note says
`W2` "has nothing to call yet" when branch-based verification is implemented and
tested. This is the `W10` truth-up for the locking and trunk-discipline half of
GIP-0003.

**Method, and its limits.** This is a source-level audit — call-site greps and
reading the enclosing functions. Nothing here was built or executed, so "landed"
means *the code and its tests are present and say so*, not *observed passing*.
Items that could not be settled by reading are marked **UNVERIFIED** rather than
guessed either way. Two claims made earlier in the session on the strength of a
lock annotation alone turned out to be over-broad; that is why the evidence
column exists.

## Summary

| Item | Claim | Status |
|---|---|---|
| `W1` | No trunk writes in the verification path | **2 of 3** — one deletion target deliberately retained |
| `W2` | Branch-based verification | **landed**, all three gap rows have tests |
| `W3` | One client per node | **landed** |
| `W4` | Bound the round-trip that stays under `cs_main` | **mechanics landed, the decision is not** |
| `W5` | Exactly one trunk writer | **invariant holds; the comment and route test do not exist** |
| `W6` | Ordered transition intent queue | **UNVERIFIED** — no queue found by grep |
| `W7` | Producer barrier | **landed** at all three required entry points |
| `W8` | Repair, not prevention | **partly evidenced** |
| `W9` | Invariant tests for the rule | **(a) (b) landed; (c) (d) not found** |
| `W10` | Documentation truth-up | in progress — this file, plus the corrections in §11 |

The single genuinely open *decision* is `W4`'s recorded verdict (§4). Everything
else is either done, a small gap, or a question of test coverage.

## W1 — Strip every trunk write out of the verification path

Two of the three §3 deletion targets are gone from the verification path:

| Target | Where it lives now |
|---|---|
| `client.EnsureContextSize(...)` | Only [`ctam_sync.cpp:250`](../../../../../src/node/ctam_sync.cpp) and `:463` — the reconciliation path — plus unit tests. Absent from `ctam_miner.cpp`. |
| `RequireCtamTrunkState(...)` | Only [`ctam_miner.cpp:260`](../../../../../src/node/ctam_miner.cpp) and `:346`, both inside `SolveHeader`, i.e. mining. |

`VerifyHeaderOnce` states the resulting property in a comment at
[`ctam_miner.cpp:434-437`](../../../../../src/node/ctam_miner.cpp), and the
"done when" test exists:
`verify_header_rewinds_to_off_tip_parent_without_mutating_trunk`
([`ctam_miner_tests.cpp:1063`](../../../../../src/test/bng/ctam_miner_tests.cpp)).

**What remains: the third target is still there, and is now pinned by a test.**
[`ctam_miner.cpp:449`](../../../../../src/node/ctam_miner.cpp) still short-circuits:

```cpp
const auto status = client.Status();
if (CtamTrunkMatchesBlock(status, expected_parent_height + 1, header.GetHash(),
                          difficulty.major_ctam_difficulty_context_size)) {
    return { .status = CtamVerificationStatus::VALID, ... };
}
```

`trunk-write-discipline.md` §3 asks for this to go: *"Answers 'is this header
valid?' by reading where the trunk sits. Harmless as a self-mined fast path,
illegitimate as a validity oracle."* It has not gone, and
`verify_header_short_circuits_when_ctam_status_matches_next_block`
([`ctam_miner_tests.cpp:851`](../../../../../src/test/bng/ctam_miner_tests.cpp))
asserts the behaviour — so this is a standing decision, not an oversight.

That needs resolving one way or the other, because it is the one place where
acceptance still reads local trunk position, and
[`ContextualCheckBlockHeader.md`](ContextualCheckBlockHeader.md) §"CTAM proof
validation is a separate check" requires that *"consensus acceptance MUST NOT
vary according to a local runtime option or the availability of an external REST
service"* and that every node produce identical acceptance results. The
predicate only fires when the trunk already sits **on the header being verified**
— which a node reaches only by mining or connecting it, both of which imply
prior validation — so the practical divergence window is narrow. But narrow is a
different claim from absent, and the doc and the code currently disagree in
writing. Either delete it per §3, or amend §3 to record why a trunk-position
fast path is sound and bound its scope.

## W2 — Branch-based verification: landed

Fork with tip preconditions → rewind to the header's parent → hash with
`clone_from` → release, never commit. The three **Missing** rows the item is
gated on each have a test:

| Gap row | Test |
|---|---|
| parent behind the trunk | `verify_header_rewinds_to_off_tip_parent_without_mutating_trunk` (`:1063`) |
| competing side chain | `verify_header_rewinds_to_common_ancestor_and_replays_competing…` (`:1111`) |
| headers-first batch >1 ahead | `verify_ordered_headers_chain_one_retained_lineage` (`:1207`) |

Also present: `verify_first_header_maps_genesis_to_ctam_zero_state` (`:1245`),
`verify_header_rejects_wrong_rewind_response_metadata` (`:1180`).

§6 of `trunk-write-discipline.md` — *"the client still has zero branch routes, so
branch-based verification has nothing to call yet"* — is stale.

## W3 — One client per node: landed

[`validation.cpp:118`](../../../../../src/validation.cpp) uses
`chainman.GetCtamMiningBackend()`; `VerifyHeaderOnce` uses `*m_client`. No
`CtamMiningBackend` or `CtamRestClient` is constructed per header, which is the
item's "done when". The §3 row naming
`validation.cpp:113 node::CtamMiningBackend{gArgs}` is stale.

## W4 — The round-trip under `cs_main`: mechanics landed, decision open

This is the real remaining item, and it is a *decision*, not a defect.

> Told as a deck of diagrams — the two call stacks side by side, what the lock
> actually protects, and the split the code already points at:
> [`doc/bng/diagrams/lock-analysis/w4-lock-scope/`](../../../diagrams/lock-analysis/w4-lock-scope/README.md).

Landed: connection reuse (via `W3`); a per-call timeout
([`ctam_client.h:26`](../../../../../src/crypto/ctam_client.h) `timeout_ms`,
`:348` `m_timeout_ms`); and the failure taxonomy that separates "invalid header"
from "could not evaluate" — `CtamVerificationStatus` is five-way
(`VALID`, `INVALID_HEADER`, `BRANCH_STATE_MISMATCH`, `TRUNK_MOVED`,
`BACKEND_UNAVAILABLE`), surfaced distinctly at
[`validation.cpp:4258-4274`](../../../../../src/validation.cpp) as `high-hash`
versus `ctam-state-mismatch` / `ctam-trunk-moved` / `ctam-unavailable`, with
`IsTimeout()` handled separately in the miner. Covered by
`verify_header_failure_taxonomy` (`:1307`).

**Not landed: the verdict.** `W4` asks to *"record a verdict in
[`HasValidProofOfWork-vs-ContextualCheckBlockHeader.md`](HasValidProofOfWork-vs-ContextualCheckBlockHeader.md)
on whether the check can be hoisted out of the lock-held path at all."* That file
contains no such verdict (no occurrence of a hoisting decision). So the standing
position is the §3 sentence — *"a synchronous round-trip under the global lock
survives this cleanup. That is a real cost"* — with no decision recorded on
whether it must.

Two reasons to write it down rather than leave it implicit:

1. It is the last GIP-0003 item that can change the shape of the validation path,
   and `ContextualCheckBlockHeader.md` §"CTAM proof validation is a separate
   check" already contemplates the alternative: *"If the final proof can be
   checked from the header alone, its cryptographic check may move to
   `CheckBlockHeader()`."*
2. Without it recorded, the cost gets rediscovered as a suspected bug. It did,
   in this session's `broken_tests.md` group 3 triage, where a `cs_main`
   annotation was mistaken for a demonstrated cause of RPC timeouts. Note also
   that nothing here establishes that this round-trip *does* cause observable
   contention — that was asserted without measurement and has since been
   retracted; one group-3 test passes at low parallelism.

## W5 — Exactly one trunk writer: invariant holds, artefacts missing

The grep-level invariant the item defines does hold. `GetCtamTrunkMutex()` is
locked only in [`ctam_sync.cpp`](../../../../../src/node/ctam_sync.cpp) (`:209`,
`223`, `239`, `286`, `333`, `436`, `454`, `477`) and at
[`ctam_miner.cpp:258`](../../../../../src/node/ctam_miner.cpp) and `:346` — both
inside `SolveHeader`, the mining winner path — plus three test fixtures. That
matches "commit/rewind/resize routes appear in `ctam_sync.cpp` and the mining
winner path only".

Two "done when" artefacts are absent:

- **The stated comment.** `GetCtamTrunkMutex()` at
  [`ctam_miner.cpp:190-193`](../../../../../src/node/ctam_miner.cpp) is four
  lines with no comment. The single-writer rule is the kind of invariant that
  decays silently without it; `ctam_sync.h:42` refers to the mutex but does not
  state the rule.
- **The route test.** No test was found that fails if verification regains a
  trunk call. `W1`'s test asserts trunk *state* is unchanged, which is weaker: a
  call that mutates and restores, or mutates on a path the test does not take,
  would pass.

## W6 — Ordered transition intent queue: UNVERIFIED

Grepping `ctam_sync.h` for a queue turns up only a passing mention at
[`ctam_sync.h:85`](../../../../../src/node/ctam_sync.h) — "validation-interface
callbacks queued by earlier tip movement" — and no queue member or type. Either
the capture-under-`cs_main` / drain-off-lock shape of §2 rule 2 lives elsewhere,
or it is not implemented and the reorg-shape capture is still implicit in the VI
stream. **Not resolved by reading; needs someone who knows where the transition
shape is recorded.** Note that `W8`'s repair machinery would mask an absent
queue in ordinary operation, so its apparent health is not evidence for `W6`.

## W7 — Producer barrier: landed

`EnsureCtamProducerReady` ([`mining.cpp:174`](../../../../../src/rpc/mining.cpp),
which asserts `AssertLockNotHeld(cs_main)`) is called at exactly the three places
the item names:

| Site | Entry point |
|---|---|
| `:214` | `generateBlocks()` — shared by `generate`, `generatetoaddress`, `generatetodescriptor` |
| `:423` | `generateblock()` |
| `:913` | `getblocktemplate()` |

## W8 — Repair, not prevention: partly evidenced

`EnsureCtamAlignedTo` exists at
[`ctam_sync.h:36`](../../../../../src/node/ctam_sync.h) and is documented as
"must not be called with `cs_main` held". The phase F/G/H commits on this branch
describe runtime repair, startup reconciliation, persistence repair and
snapshot-load preconditions converging on one reconciliation path, and deep
rewinds past the runway going to reset + replay — which is the item's shape.
Not audited call-site by call-site here; the "done when" (a running node repairs
a lagging or over-advanced trunk without restart, CTAM problem codes surviving
into the diagnostic) is a runtime property this audit cannot check.

## W9 — Invariant tests: half found

| Sub-item | Status |
|---|---|
| (a) validating headers never moves trunk or context size | **landed** (`:1063`, `:1111`). The stated variant "including a side-chain header at a *different* `nMajorWorkCtxSize` than the tip's" was not separately identified. |
| (b) commit mid-verify → typed `409 tip-mismatch` + retry, never torn | **landed** — `verify_header_rebuilds_once_after_tip_mismatch` (`:1272`), matching the retry-once loop at `ctam_miner.cpp:408-423`. |
| (c) verification during an active mining job neither cancels it nor returns `409 mining-job-running` | **not found.** `tip_change_stops_active_mining_job` (`:936`) is a different claim — it asserts a tip change *does* stop a job. The verify-vs-mining interaction appears untested, and it is the one that would catch a regression re-coupling the two. |
| (d) a non-mining node's trunk tracks the tip across connect, disconnect and reorg | **not found** in `ctam_miner_tests.cpp`. May be covered functionally (`ctam_node_isolation.py`); unverified. |

(c) is worth attention: it is precisely the invariant that keeps Corollary B
true as the code changes.

## Corrections owed to `trunk-write-discipline.md` (W10)

| Section | Correction |
|---|---|
| §3 table, rows 1–2 | `EnsureContextSize` and `RequireCtamTrunkState` are already out of `VerifyHeader`. Mark done. |
| §3 table, row 3 | `CtamTrunkMatchesBlock` early-return is **still present and tested**. Either delete it or record why it stays (see `W1` above). |
| §3 table, row 4 | `validation.cpp:113 node::CtamMiningBackend{gArgs}` no longer exists; the backend is node-scoped. Mark done. |
| §3 closing paragraph | Still accurate: the round-trip under `cs_main` survives, and is `W4`. |
| §6 order note | "`W2` is gated on the CTAM 0.5.0 client port … the client still has zero branch routes" is stale — `W2` is implemented and tested. |
| §5 `W4` | Add the verdict, or record explicitly that the hoisting question is deferred and why. |
| §5 `W5` | Comment on `GetCtamTrunkMutex()` and the route test are still outstanding. |

## Relationship to test triage

[`broken_tests.md`](../../../../../broken_tests.md) group 3 (RPC calls exceeding
the 30 s timeout) has **no established cause**. It is not a GIP-0003 item and
should not be treated as one until measured — the available evidence points at
machine load from the 4-job run that produced the list, which OOM-ed 24 GB.
`W4` is the right home for the `cs_main` window itself, as a cost to bound, not
as that group's diagnosis.
