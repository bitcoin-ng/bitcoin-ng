# CTAM state algebra

Why the operations BNG orchestrates are sound, and what they cost. This page is the *why* under
[`ctam-branches-vs-trunk.md`](ctam-branches-vs-trunk.md)'s *what*. Read it if you are changing
reconciliation, disconnect, or reorg handling — every one of those leans on a property stated
here, and each is easy to get backwards from the endpoint names alone.

Everything below is a property of the CTAM 0.7.2 server, condensed from its code and design notes
(`doc/CXOR.md`, `doc/SLIDING_CTX.md`, `doc/REWIND_BRANCH.md`, and CTAM-0005/CTAM-0008 in the CTAM
tree). The CTAM server is authoritative; this page exists so a BNG developer does not have to
re-derive it. **§6 was inverted by 0.7.0** — the trunk now carries a real identity — and amended by
0.7.1, which split the *network* identity out of it. Read it rather than relying on remembered text.
**§7 changed in 0.7.2**: the bottom of the journal is `S0`, and it is a rewind target like any
other.

## 1. CXOR: what one calculation actually does

For each input bit `B[i]`, against effective state `A` (branch overlay first, trunk fallback):

```text
1. k = the sliding window over the previous context_size input bits
2. a = A[k]
3. O[i] = a XOR B[i]                      # emit
4. A[k] := B[i]                           # write back
5. shift B[i] into the window
```

Three consequences a caller must internalise:

- **The write-back is an overwrite, not an XOR.** Step 4 leaves `A[k] == B[i]` either way (when
  `O[i] == 0` the bit already matched, so no store is needed). CXOR is therefore *idempotent in
  state*, and **replaying the same input is destructive, not restorative**. There is no "apply it
  twice to undo it" at the CXOR level. Inverting the stream mapping needs a separate inverse
  function, which the daemon does not expose over REST.
- **The window is state.** The final window value is stored as the branch's `last_ctx_seed` and
  seeds the next call on that branch. A fresh branch falls back to the trunk's `prev_ctx_seed`.
  Restoring bits without restoring the seed produces a state that looks right and diverges on the
  very next call — silently.
- **Only the branch changes.** Trunk is read-only for the whole of CXOR.

`POST /crypto/cta_sha256` is not one CXOR: each injection round feeds a 32-byte snapshot of the
SHA-256 working variables through `cxor`, so one hash performs `injection_rounds_difficulty`
CXOR calls, and a nonce search performs that many *per attempt*. The compression rounds are
lossy — the header bytes are not recoverable from the digest. What survives a hash, and what a
commit actually promotes, is the branch's **accumulated overlay**: the set of addresses whose
bits ended up differing from the trunk.

## 2. Commit is a GF(2) bit flip

Commit walks the branch overlay's keys and **flips** the trunk bit at each index, discarding the
stored value:

```text
T_after[k] = T_before[k] XOR 1     for k in keys(B)
T_after[k] = T_before[k]           otherwise
```

This is sound only because of the overlay invariant — *an entry exists if and only if its value
differs from the trunk* — which makes flipping equivalent to assigning. So a committed branch is
really an **indicator vector** `e(B)` over the addresses it touched, and trunk history is a sum
in GF(2):

```text
T_N = T_0 XOR e(B_1) XOR ... XOR e(B_N)
```

XOR is self-inverse, so **a journaled commit doubles as an undo record.** That single fact is
what makes rewind possible at all, and it is why rewind is *overlay algebra, not re-computation*:
going back in time re-runs no CXOR and needs no inverse transform.

## 3. Rewind: fold K operands into one overlay

To present the state at `N-K` while the live trunk stays at `N`:

```text
D_K = e(B_N) XOR e(B_(N-1)) XOR ... XOR e(B_(N-K+1))
```

Within one logical context size, `D_K` is the **symmetric difference** of the K most recent
operand key sets, *not* their union.
An address written by two blocks was flipped twice, so undoing both means flipping it zero times;
a union leaves exactly those addresses inverted and corrupts the view silently. This trap is
worth knowing even though the daemon does the fold, because it is the first thing to suspect if a
rewound digest is wrong in a way that scales with `K`.

Two more properties that shape the orchestration:

**The stored values are post-commit values.** A committed branch's overlay stores `T_j[k]` — the
value *after* block `j` landed — so after the commit those values equal the current trunk bits.
Cloning a journal entry therefore yields a branch that is **inert**: an exact view of the live
trunk, not the historical one. The undo record is only usable with each value **negated**
(`T_(j-1)[k] = NOT T_j[k]`). Anything on the BNG side that tries to reconstruct history by
cloning is wrong in a way that produces plausible output.

Across a context-size transition CTAM also reverses the journaled resize operations, in newest-
to-oldest order, restoring retained backing before changing the logical size. The request's
`tip_context_size` and `back_to_context_size` are fail-closed assertions against that derived
history; the caller does not choose the resulting size.

**The seed comes from the oldest folded entry.** The rewound branch's `last_ctx_seed` is set to
the `prev_ctx_seed` recorded by the oldest entry in the folded segment — the seed as it stood at
the target checkpoint. See §1: bits without the seed are not a restored state.

## 4. What branch rewind costs, and what it does not touch

`POST /branches/{key}/rewind` produces an ordinary branch. `cxor`, `clone`, and `cta_sha256` all
work on it unchanged, because they only ever go through the overlay's read/write path.

| | |
|---|---|
| Trunk | **not touched** |
| Journal / `rewind_depth` | **not consumed** — multiple rewound branches can coexist at different depths |
| Other branches | untouched |
| Mining interlock | **none needed** — the call does not move the trunk |
| Overlay size | `\|D_K\|`, bounded by the sum of the folded operand sizes; independent of `context_size` |
| Cost signal | `overlay_entries` in the response |

Calibration: a real block at `context_size = 12` with 4 injection rounds accumulates ~450 overlay
entries. At production context sizes with megabyte payloads, `\|D_K\|` can reach millions of
entries, and each costs ~60 bytes in the daemon's current representation. A deep rewind is not
free; `overlay_entries` is the number to watch.

## 5. Rewind-aware commit

```text
trunk_rewind(K)  ==  branch_rewind(K) + untouched pure-pop commit
```

The bits work out because commit flips the trunk at exactly `keys(R) = D_K`, giving
`T_N XOR D_K = T_(N-K)`. The seed works out because `R.last_ctx_seed` is already the target
checkpoint's seed and commit propagates it unchanged.

**Pure pop is selected by provenance plus an untouched branch.** A branch produced by rewind
carries provenance that survives clone and persistence and is revalidated against the live
journal immediately before commit. When it is still untouched and the commit has no checkpoint
metadata, CTAM pops the K journal entries and restores the target checkpoint, logical size, seed,
and trunk identity.

**The target may be `S0`** (0.7.2). Rewinding the whole retained journal lands on the reset state
that precedes the first committed block, and popping there restores its recorded `trunk_hash`,
bits and seed and sets `bng_height`/`bng_block_hash` back to null. `S0` is a state, not a block,
so it is addressed by **null** `back_to_height` *and* `back_to_block_hash` — the absence is the
address, one without the other is `422`, and a fabricated height-0 checkpoint is `409`. This is
not a reset: a reset discards the journal, a pop consumes it.

**A dirty rewind branch is a replacement reorg.** If hashing or CXOR mutates the branch, the
commit must supply the replacement tip's `bng_height` and `bng_block_hash`. CTAM removes the old
suffix, composes its folded operand with the dirty branch overlay, and appends a new operand
relative to the rewind base. The replacement tip therefore remains rewindable. Omitting metadata
is atomically rejected as `409 reorg-metadata-required`; dirty work is never silently committed
as a pure pop.

**The mining interlock moved, it did not disappear.** Trunk rewind refused while a mining job
ran. Branch rewind needs no interlock; the **rewind-aware commit** carries it instead, and returns
`409` while a job is running. Orchestrations that used to check for a running job before rewinding
must now check before committing.

## 6. Lineage is checked by `(height, block_hash)`; `trunk_hash` names the state

**Changed in CTAM 0.7.0.** Before it, this section said flatly that the trunk carried no identity,
and it was right: `trunk_key: u64` was *inferred* on load, fell back to `0` in three arms meaning
"could not determine", and reused values because branch keys restart at `1` after every commit.
A chain that committed the first branch it created after each block had `trunk_key == 1` at *every*
height. CTAM-0008 replaced it with a chained 32-byte `trunk_hash`, and the two halves of the old
claim now have different answers.

**What is now true.** `trunk_hash` **never repeats.** Every commit chains a new value from the
previous hash and a digest of the delta it applied — including a commit that carries no BNG
checkpoint metadata, which moved trunk bits and so must move the identity. The initial state S0 is
derived from configuration alone. Three things follow that were false before:

- **`parent_trunk_hash == trunk_hash` is a sound generation check**, not merely an orphan heuristic
  that happens to work. It survives a restart.
- **`trunk_hash == network_s0_hash` is an exact "the trunk is at `S0`" test**, and it
  needs nothing computed: both values are on the same `/status` response. BNG resets at context
  size 27, so a freshly reset BNG server reports the two as equal — and so does one that has been
  rewound all the way back to `S0`, which is the same state by every observable.
  See [`api/08-data-models.md`](api/08-data-models.md#trunk-identity-the-cross-repo-encoding).
- **A rewind to height *N* restores the hash observed at *N* before**, and `S0` is included: the
  full-journal pop restores the reset origin value. Cross-*node* agreement is
  weaker than it first appears and is stated carefully below. Seed divergence — two nodes with
  different `resize_seed_blob`, or the same blob and opposite `always_preseed_random_state` — used
  to look identical from outside and silently derive different block ids. **`network_s0_hash`
  catches it at startup**, before anything else touches the server, and keeps catching it
  afterwards: it does not move when the trunk resizes or commits.

**What is still true, and is the more important half.** Lineage in the rewind path is *still*
checked by `(height, block_hash)` — both the live-tip check and the journal chain check — and that
is deliberate, not an oversight waiting on this change. `trunk_hash` says *which state CTAM is in*;
it does not say *which block that is*, because S1+ is not independently computable by BNG. A node
that has never seen the chain cannot derive the hash for height *N*, so it cannot use one to ask
for a rewind. The two identities answer different questions and neither replaces the other:

| Question | Answer |
|---|---|
| Is the CTAM server in the state I last saw? | compare `trunk_hash` |
| Has it committed anything since reset? | `trunk_hash == network_s0_hash`, both off one response |
| Is this the right *network's* server? | compare `network_s0_hash` against the value derived from `chainparams` |
| Is this branch still valid against the live trunk? | compare `parent_trunk_hash` to `trunk_hash` |
| Which block does the trunk hold, and where may I rewind to? | `(height, block_hash)` — unchanged |
| Do two *nodes* hold the same chain? | `(height, block_hash)` is the answer; `trunk_hash` agrees too, conditionally — see below |

**Cross-node agreement is conditional on commit cadence.** CTAM-0008 states that two instances
which replayed the same chain report the same `trunk_hash`. That is true when they committed the
same way, and false when they did not: the value chains one link per commit over a digest of that
commit's delta, so a client that folds sixteen blocks into one commit produces one link where a
per-block client produces sixteen — same chain, same block ids, byte-identical trunk bits,
different identity. The chained-delta design is working as intended there; it distinguishes
histories, not states.

BNG used to *be* that counterexample: `-reindex` batched its commits (30 blocks in 8, measured)
while ordinary sync committed once per block. It no longer does, and BNG now holds the stronger
form as an invariant it commits to:

> **`trunk_hash` is a function of the chain, and of nothing else** — same chain, same identity,
> whether the node mined it, verified it from a peer, reindexed it, or reorged onto it.

That needs one property from each side. BNG's is one hash, one commit, on every path that moves
the trunk. **CTAM's is that a rewind restores the recorded identity rather than chaining a new
link** (`rewind_restores_the_recorded_trunk_hash`) — without it a reorged node could never agree
with one that synced the winner directly, since it made strictly more trunk mutations, and no
client-side cadence rule could repair that. Guarded from BNG's side by
`ctam_cross_node_trunk_identity.py`, whose fork case exercises exactly that.

The *condition* still belongs in the upstream statement of the claim, because it is a property of
the client and the next client to batch commits will diverge again, correctly.

`(height, block_hash)` remains the *definitive* cross-node answer: it is what the consensus rules
are about, and it needs no assumption about how the other side got there.

BNG-side code may therefore now cache and compare `trunk_hash` across blocks. It may **not** derive
one, and it must not start naming rewind targets by hash.

### 6.1 The observability payoff

The consistency properties above are the mechanism. The reason to care is what they make
*visible*, and it is worth stating separately because it is the part that changes how the system
is debugged and tested.

Every mutation of the trunk now leaves a mark, and the marks are ordered. `trunk_hash` moves on
every commit — checkpointed or not — and on nothing else, so the sequence of values a CTAM server
reports **is** the sequence of trunk mutations it performed. That gives three things the previous
counter could not:

- **A total order over trunk state, readable from outside.** Before, "the trunk moved" was
  inferred from height metadata BNG itself had supplied — an assertion echoed back, not a
  derivation. Now the server states it, and states it in a value that cannot silently recur.
- **Attribution of each CTA-SHA256 result to the state it was computed against.** A digest is
  meaningful only relative to a trunk, and until now nothing in a log line or a test assertion
  named that trunk. `(trunk_hash, digest)` is a complete statement; `digest` alone never was.
- **Falsifiable expectations in tests.** A functional test can now assert *which* state a hash was
  taken against, that a restart came back to the same state, that a rewind landed where it claimed,
  and that a node which was supposed to touch nothing is still at S0. Each of those was previously
  either unasserted or asserted through a proxy that could pass while wrong — which is the specific
  failure mode catalogued in
  [`../gip/GIP-0003-dual-mining-difficulty/tests/trunk-hash-test-reaudit.md`](../gip/archived/GIP-0003-dual-mining-difficulty/tests/trunk-hash-test-reaudit.md).

## 7. Where the runway ends

The journal retains at most `rewind_history_depth` operands (default 288 since CTAM 0.6.0 —
Core's `MIN_BLOCKS_TO_KEEP`, two days at a 10-minute target; 16 before that), and:

- **only commits carrying `bng_height` + `bng_block_hash` are retained.** A commit without
  checkpoint metadata **clears the whole stack**, because the trunk moved with no replayable undo
  record. BNG must never use the metadata-free commit form.
- **context-size changes are part of the retained transition.** Resize creates persisted pending
  transition data, the next checkpointed commit consumes it, and rewind restores the historical
  logical size and any overwritten backing. A resize does not normally shorten the runway.
- **backing retention is bounded.** If history would pin backing more than
  `max_backing_drift_bits` above the live logical size, CTAM explicitly evicts the entries that
  need it. `/status.rewind_usable_depth` is therefore the planning value; raw `rewind_depth`
  alone is not a promise that every entry is traversable.
- one commit consumes one slot regardless of how many blocks it represents; a fast-forward run
  that commits once can only be rewound to *before* the run.
- **the floor of a full journal is `S0`, and it is reachable** (0.7.2). The oldest operand's parent
  is the reset state, so unwinding everything lands there rather than stopping one operand short.
  It is counted in `rewind_usable_depth`, named by a null `back_to_height`/`back_to_block_hash`
  pair, and advertised by `rewind_can_reach_s0`. Once `rewind_history_depth` evicts that operand
  the flag goes `false` and asking for `S0` answers `409`.

Past the usable runway, the only recovery is `POST /admin/reset` plus ordered replay
([OUC-003](orchestration/OUC-003-restart-reconciliation/README.md)). Read `rewind_depth` from
`GET /admin/state` for the persisted count, but plan a live jump with
`GET /status.rewind_usable_depth` and its oldest checkpoint fields — plus `rewind_can_reach_s0`,
because `rewind_oldest_height` is null both for an empty runway and for an `S0` floor.

## 8. A rewound branch cannot outlive its trunk generation

Its overlay values are literal negations of *that* trunk's bits, so it is meaningless against any
other. This is safe by construction: every path that changes the trunk — commit, reset, state
load — clears the branch registry. Nothing to remember, but it does mean a rewound branch is
destroyed by an unrelated commit exactly like any other branch
([OUC-004](orchestration/OUC-004-trunk-commit-impact/README.md)).

## See also

- [`ctam-branches-vs-trunk.md`](ctam-branches-vs-trunk.md) — the two-layer lookup model
- [`api/04-branches.md`](api/04-branches.md) — `POST /branches/{key}/rewind` reference
- [`api/05-branch-operations.md`](api/05-branch-operations.md) — ordinary and rewind-aware commit
- [`orchestration/OUC-001-branch-rewinding/README.md`](orchestration/OUC-001-branch-rewinding/README.md)
  — the orchestration built on this
