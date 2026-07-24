# CTAM state algebra

Why the operations BNG orchestrates are sound, and what they cost. This page is the *why* under
[`ctam-branches-vs-trunk.md`](ctam-branches-vs-trunk.md)'s *what*. Read it if you are changing
reconciliation, disconnect, or reorg handling — every one of those leans on a property stated
here, and each is easy to get backwards from the endpoint names alone.

Everything below is a property of the CTAM 0.4.0 daemon, condensed from its design notes
(`doc/CXOR.md`, `doc/SLIDING_CTX.md`, `doc/REWIND_BRANCH.md` in the CTAM tree). The daemon is
authoritative; this page exists so a BNG developer does not have to re-derive it.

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

`D_K` is the **symmetric difference** of the K most recent operand key sets, *not* their union.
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

## 5. Rewind + commit == the retired trunk rewind

```text
trunk_rewind(K)  ==  branch_rewind(K) + pop-mode commit
```

The bits work out because commit flips the trunk at exactly `keys(R) = D_K`, giving
`T_N XOR D_K = T_(N-K)`. The seed works out because `R.last_ctx_seed` is already the target
checkpoint's seed and commit propagates it unchanged.

**Pop mode is selected by provenance, never by the caller.** A branch produced by rewind carries
that provenance (it survives clone and persistence, and is revalidated against the live journal
immediately before commit). Its commit pops the K journal entries instead of pushing one, and
restores `trunk_key` and the checkpoint from the oldest popped entry rather than from the request
body — any checkpoint fields sent with a pop-mode commit are ignored. The gate matters: a
pop-mode commit of an *ordinary* branch would discard K real operands unrecoverably.

**The mining interlock moved, it did not disappear.** Trunk rewind refused while a mining job
ran. Branch rewind needs no interlock; the **pop-mode commit** carries it instead, and returns
`409` while a job is running. Orchestrations that used to check for a running job before rewinding
must now check before committing.

## 6. Lineage is checked by `(height, block_hash)`, not `trunk_key`

`trunk_key` is **not unique over time.** Branch keys restart at `1` after every commit (commit
clears the registry, and allocation is `max(live keys) + 1`), and commit adopts the committed
branch's key as the new generation id. A chain that commits the first branch it creates after
each block therefore has `trunk_key == 1` at *every* height.

So `trunk_key` is a per-generation token, adequate for spotting an orphan, useless as a chain
identity. Every lineage check in the rewind path — the live-tip check and the journal chain check —
is stated in `(height, block_hash)`, the identity BNG itself uses. Any BNG-side code that
persists or compares `trunk_key` across blocks is relying on something that is not an identity.

## 7. Where the runway ends

The journal retains at most `rewind_history_depth` operands (default 16), and:

- **only commits carrying `bng_height` + `bng_block_hash` are retained.** A commit without
  checkpoint metadata **clears the whole stack**, because the trunk moved with no replayable undo
  record. BNG must never use the metadata-free commit form.
- **every folded entry must carry the same `context_size` as the live trunk**, or the rewind is
  rejected with `409`. A resize therefore truncates the recovery runway at the epoch boundary —
  loudly, not silently. See [OUC-005](orchestration/OUC-005-context-resize-and-stale-work/README.md).
- one commit consumes one slot regardless of how many blocks it represents; a fast-forward run
  that commits once can only be rewound to *before* the run.

Past the runway, the only recovery is `POST /admin/reset` plus ordered replay
([OUC-003](orchestration/OUC-003-restart-reconciliation/README.md)). Read `rewind_depth` from
`GET /admin/state` before planning a jump.

## 8. A rewound branch cannot outlive its trunk generation

Its overlay values are literal negations of *that* trunk's bits, so it is meaningless against any
other. This is safe by construction: every path that changes the trunk — commit, reset, state
load — clears the branch registry. Nothing to remember, but it does mean a rewound branch is
destroyed by an unrelated commit exactly like any other branch
([OUC-004](orchestration/OUC-004-trunk-commit-impact/README.md)).

## See also

- [`ctam-branches-vs-trunk.md`](ctam-branches-vs-trunk.md) — the two-layer lookup model
- [`api/04-branches.md`](api/04-branches.md) — `POST /branches/{key}/rewind` reference
- [`api/05-branch-operations.md`](api/05-branch-operations.md) — commit and pop-mode commit
- [`orchestration/OUC-001-branch-rewinding/README.md`](orchestration/OUC-001-branch-rewinding/README.md)
  — the orchestration built on this
