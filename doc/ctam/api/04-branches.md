# Branch Endpoints

Branch endpoints manage the branch lifecycle: listing, creating, querying, rewinding, and releasing
individual branches.

## GET /branches

List all branches in the machine.

### Request

```
GET /branches
```

### Response

**Status:** 200 OK

```json
{
  "branches": [
    {
      "key": 1,
      "name": "experiment-1",
      "parent_trunk_hash": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
      "context_size": 27,
      "orphan": false,
      "cxor_count": 5,
      "overlay_entries": 4211,
      "last_ctx_seed": 1670,
      "rewind": null
    },
    {
      "key": 2,
      "name": null,
      "parent_trunk_hash": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
      "context_size": 27,
      "orphan": false,
      "cxor_count": 0,
      "overlay_entries": 0,
      "last_ctx_seed": null,
      "rewind": null
    }
  ]
}
```

### Response Fields

- **branches** (array) — List of all branches
  - **key** (integer) — Unique branch identifier
  - **name** (string or null) — Optional human-readable name
  - **parent_trunk_hash** (string) — Trunk identity this branch forked from, 64-char lowercase hex
  - **context_size** (integer) — Logical address width owned by this branch
  - **orphan** (boolean) — Explicit persisted orphan lifecycle state
  - **cxor_count** (integer) — Number of CXOR operations performed on this branch
  - **overlay_entries** (integer) — Number of entries in the sparse trunk-diff overlay
  - **last_ctx_seed** (integer or null) — Sliding-window seed for the next CXOR call
  - **rewind** (object or null) — Historical provenance (`tip_*`, `back_to_*`, and
    `num_of_commits`) when the branch was materialised by rewind

### Use Cases

- List all active branches
- Monitor branch state and parent relationships
- Identify orphaned branches
- Track CXOR operation counts

### Example

```bash
curl http://127.0.0.1:8080/branches
```

---

## POST /branches

Create a new branch.

### Request

```
POST /branches
```

**Body (optional):**
```json
{
  "expect_height": 812345,
  "expect_block_hash": "00000000000000000000abc..."
}
```

The body may be omitted entirely — the historical bodyless form still works and is still the
common case. When present, both fields must be sent together and are checked against the live
trunk checkpoint, so a branch is never forked from a generation the caller did not intend. See
[Tip preconditions](02-auth-errors.md#tip-preconditions).

### Response

**Status:** 200 OK

```json
{
  "new_branch_key": 3
}
```

### Response Fields

- **new_branch_key** (integer) — Key of the newly created branch

### Behavior

- **Parent:** New branch's parent is the current trunk identity (`trunk_hash`)
- **Orphan status:** Initially `false` (parent is trunk)
- **Name:** Always `null`; the optional body carries only tip preconditions. Use
  `POST /branches/{key}/clone` or the crypto endpoints' `branch_name` to get a named branch
- **State:** An **empty overlay**, not a copy of the trunk. A branch stores only the bits that
  differ from the trunk; reads fall through to the trunk. This is why creating a branch is
  cheap regardless of `context_size`
- **Key:** `max(existing branch keys) + 1`, or `1` when no branches exist

### Use Cases

- Create a new experimental branch
- Start a new transformation sequence

### Example

```bash
curl -X POST http://127.0.0.1:8080/branches
```

Response:
```json
{
  "new_branch_key": 3
}
```

---

## GET /branches/{key}

Get detailed information about a specific branch.

### Request

```
GET /branches/{key}
```

**Path Parameters:**
- **key** (integer) — Branch key

### Response

**Status:** 200 OK

```json
{
  "key": 1,
  "name": "experiment-1",
  "parent_trunk_hash": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
  "orphan": false,
  "cxor_count": 5,
  "overlay_entries": 4211,
  "last_ctx_seed": 1670,
  "rewind": null
}
```

### Response Fields

Same as in `GET /branches` response, but for a single branch.

### Error Cases

| Status | Scenario              |
| ------ | --------------------- |
| 404    | Branch does not exist |

**Error Response:**
```json
{
  "type": "about:blank",
  "title": "Not Found",
  "status": 404,
  "detail": "Branch not found"
}
```

### Use Cases

- Get details of a specific branch
- Check if a branch is orphaned
- Query CXOR operation count
- Verify branch existence before performing operations

### Example

```bash
curl http://127.0.0.1:8080/branches/1
```

---

## DELETE /branches/{key}

Release a branch. The trunk, the rewind journal, and every other branch are untouched.

### Request

```http
DELETE /branches/{key}
```

No request body.

### Response

```json
{
  "status": "deleted",
  "branch_key": 1
}
```

### Error Cases

| Status | Scenario              |
| ------ | --------------------- |
| 404    | Branch does not exist |

### Behavior

- **In-memory only.** Like `POST /branches`, branch release is not checkpointed on its own; the
  disk copy catches up at the next commit, resize, or `POST /admin/state/save`.
- **A running mining job cannot be disturbed.** The job's base branch is owned by its worker task
  and is absent from the branch map for the job's duration, so it is not reachable here — a
  `DELETE` against its key answers `404` until the job finishes.

### Use Cases

- Discard a verification branch that is deliberately never committed — the stateful verifier
  forks, rewinds, hashes, and must then let go. Without this, branches left the map only via the
  wholesale clear on commit, so a run of header checks grew it without bound.
- Drop the intermediate branches of an ordered replay run once the last `branch_key` has been
  chained into the next `clone_from`.

### Example

```bash
curl -X DELETE http://127.0.0.1:8080/branches/1
```

---

## DELETE /branches

Release every live branch at once.

### Request

```http
DELETE /branches
```

No request body.

### Response

```json
{
  "status": "deleted",
  "deleted": 4
}
```

`deleted` is how many branches were dropped; releasing an empty map is not an error.

### Example

```bash
curl -X DELETE http://127.0.0.1:8080/branches
```

---

## POST /branches/{key}/clone

Clone an existing branch.

### Request

```
POST /branches/{key}/clone
Content-Type: application/json
```

**Path Parameters:**
- **key** (integer) — Source branch key to clone

**Body (optional):**
```json
{
  "name": "cloned-experiment-1"
}
```

### Request Fields

- **name** (string, optional) — Name for the cloned branch

### Response

**Status:** 200 OK

```json
{
  "new_branch_key": 4
}
```

### Response Fields

- **new_branch_key** (integer) — Key of the newly cloned branch

### Behavior

- **Parent:** The clone inherits the **source branch's parent** (the trunk generation), not the
  source branch itself. This preserves lineage, so a clone of a committable branch is itself
  committable
- **State:** The overlay, `cxor_count`, and sliding-window seed (`last_ctx_seed`) are all copied
  verbatim from the source
- **Rewind provenance:** Also copied. A clone of a rewound branch therefore still selects
  rewind-aware commit semantics
- **Orphan state:** The explicit `orphan` lifecycle flag is copied verbatim
- **CXOR count:** **Inherited**, not reset — a clone of a branch with `cxor_count: 5` also
  reports `5`
- **Name:** Overridden when `name` is supplied; otherwise the source's name is kept
- **Source:** Left untouched

### Error Cases

| Status | Scenario                     |
| ------ | ---------------------------- |
| 404    | Source branch does not exist |

### Use Cases

- Create a checkpoint (clone for backup)
- Parallelize experiments (clone from a mid-state)
- Create named variants for tracking purposes

### Example

Clone branch 1 with a new name:

```bash
curl -X POST http://127.0.0.1:8080/branches/1/clone \
  -H "Content-Type: application/json" \
  -d '{"name": "checkpoint-after-step-5"}'
```

Response:
```json
{
  "new_branch_key": 4
}
```

---

## POST /branches/{key}/rewind

Materialise an earlier retained checkpoint on an existing empty branch without changing the
live trunk or consuming rewind history.

### Request

```text
POST /branches/{key}/rewind
Content-Type: application/json
```

```json
{
  "tip_height": 103,
  "tip_block_hash": "0000000000000000000000000000000000000000000000000000000000000103",
  "tip_context_size": 28,
  "back_to_height": 100,
  "back_to_block_hash": "0000000000000000000000000000000000000000000000000000000000000100",
  "back_to_context_size": 27,
  "num_of_commits": 3
}
```

`num_of_commits` is optional; when present it must equal
`tip_height - back_to_height`. Both context-size assertions are required and must match the
sizes reconstructed from pending transitions and the journal. Both hashes must be 64-character
hex and the `tip_*` pair must match the live BNG checkpoint.

### Rewinding to `S0`

Send **`back_to_height: null` and `back_to_block_hash: null`** to rewind to `S0`, the reset state
that precedes the first committed block. `S0` is a state, not a block, so no height/hash pair can
address it — the absence is the address, and one field without the other is `422`. The jump
unwinds the whole retained journal, so `num_of_commits`, if given, must equal `rewind_depth`;
`back_to_context_size` is still asserted and must be the size `S0` had.

`GET /status` advertises the target with `rewind_can_reach_s0: true` (and a null
`rewind_oldest_height`, since there is no block there). It is `false` once the genesis-side
operand has been evicted by `rewind_history_depth`, and a request for `S0` then answers `409`.

Committing the untouched branch is an ordinary pure pop. It leaves the trunk bit-identical to a
reset at that context size — same trunk bits, same context seed, same `trunk_hash`, and
`bng_height`/`bng_block_hash` back to `null` — without going through `POST /admin/reset`, which
discards the journal instead of consuming it. A fabricated "block 0" checkpoint is still refused:
`S0` is reachable only by the null form.

For BNG this is how the genesis commit is undone: genesis is an ordinary block, `S1` is a real
trunk state, and the state before it is `S0`. See
[`spec/08-genesis-and-height-zero.md`](../../bng/gip/GIP-0003-dual-mining-difficulty/spec/08-genesis-and-height-zero.md).

### Response

```json
{
  "status": "rewound",
  "branch_key": 12,
  "tip_height": 103,
  "tip_block_hash": "0000000000000000000000000000000000000000000000000000000000000103",
  "back_to_height": 100,
  "back_to_block_hash": "0000000000000000000000000000000000000000000000000000000000000100",
  "num_of_commits": 3,
  "overlay_entries": 4211,
  "ctx_seed": 1670,
  "context_size": 27,
  "rewind_depth": 16
}
```

`overlay_entries` is the size of the collapsed historical diff. `rewind_depth` is unchanged by
the call. `context_size` is derived from the validated journal and becomes the branch's logical
size. Other branches, the trunk, and the retained journal are also unchanged.

### Mixed-size rewind example

Suppose checkpoint 103 used context size 27, CTAM resized to 28, and checkpoint 104 consumed that
resize. The live trunk is size 28, but the request asserts the sizes of both named checkpoints:

```bash
curl -X POST http://127.0.0.1:8080/branches/12/rewind \
  -H "Content-Type: application/json" \
  -d '{
    "tip_height": 104,
    "tip_block_hash": "0000000000000000000000000000000000000000000000000000000000000104",
    "tip_context_size": 28,
    "back_to_height": 103,
    "back_to_block_hash": "0000000000000000000000000000000000000000000000000000000000000103",
    "back_to_context_size": 27
  }'
```

The returned branch has `context_size: 27`. Subsequent branch CXOR, CTA-SHA256, or mining calls
must therefore send `context_size_difficulty: 27` (or `context_size: 27` for branch CXOR), even
while the live trunk remains size 28. An untouched commit of that branch promotes the size-27
parent checkpoint and consumes the selected journal suffix.

### Validation and errors

| Status | Scenario |
| ------ | -------- |
| 404 | Branch does not exist, or retained history is unavailable/too shallow |
| 409 | Branch is orphaned or non-empty; live tip/retained lineage/context-size assertion conflicts |
| 422 | Missing/invalid height, hash, context-size field, or `num_of_commits` |

The target branch must be live and empty (`states` empty and `cxor_count == 0`). The retained
segment is checked by `(height, block_hash)`, not `trunk_hash`, before the overlay is allocated.
No mining interlock is needed because this call does not mutate the trunk.

### Committing a rewound branch

Rewind provenance is stored on the branch and survives clone and persistence. A later
`POST /branches/{key}/commit` distinguishes two well-defined cases:

- An untouched rewind branch committed without metadata is a pure pop: it applies the historical
  overlay, pops exactly `num_of_commits` entries, and restores the rewind base checkpoint.
- A rewind branch that has been hashed/CXORed is a reorg. Its request must supply
  `bng_height` and `bng_block_hash` for the replacement tip. CTAM pops the replaced suffix,
  composes that suffix with the dirty overlay, and appends a replacement operand relative to
  the rewind base. The replacement can therefore itself be rewound later.

A dirty rewind commit without replacement metadata is atomically rejected with `409
reorg-metadata-required`. Both rewind-aware commit modes are rejected while mining is running.

The former `POST /admin/trunk/rewind` route has been retired. To move the live trunk, create an
empty branch, rewind it, then commit it.

---

## Common Workflows

### 1. Create and Query a New Branch

```bash
# Create branch
BRANCH=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)
echo "Created branch: $BRANCH"

# Query the new branch
curl http://127.0.0.1:8080/branches/$BRANCH
```

### 2. List All Branches and Filter

```bash
# Get all branches
curl -s http://127.0.0.1:8080/branches | jq '.branches'

# Get only non-orphaned branches
curl -s http://127.0.0.1:8080/branches | jq '.branches[] | select(.orphan == false)'

# Get branch keys only
curl -s http://127.0.0.1:8080/branches | jq '.branches[].key'
```

### 3. Clone a Branch as a Checkpoint

```bash
# Create and work on a branch
BRANCH=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)

# ... perform operations ...

# Clone for backup before risky operations
BACKUP=$(curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/clone \
  -H "Content-Type: application/json" \
  -d '{"name": "backup-before-large-cxor"}' | jq .new_branch_key)

echo "Backup created: $BACKUP"
```

### 4. Monitor Branch History

```bash
# List all branches with their details
curl -s http://127.0.0.1:8080/branches | jq '.branches | sort_by(.key)'
```

---

## Notes

- Branches **are** persisted: they are written to `branches.bin` alongside the trunk on every
  checkpoint, and restored on startup or `POST /admin/state/load`
- Branches do **not** survive a commit, reset, or state load: all three clear the branch registry
  (a commit consumes every branch, not just the committed one). Branch rewind itself leaves all
  branches in place
- Orphaned branches remain queryable but cannot be committed to the trunk
- The trunk is not listed in `/branches` responses; use `/status` for `trunk_hash`
- Branch keys are unique within the machine instance and are reused after the registry is
  cleared (allocation restarts from `1`)

## Related

- [Branch Operations](05-branch-operations.md) — CXOR and commit operations
- [Crypto](06-crypto.md) — CTA-SHA256 with branch management
- [Data Models](08-data-models.md) — Complete DTO schemas
- [State algebra](../state-algebra.md) — Rewind algebra, lineage, and rewind-aware commit semantics
- [OUC-001](../orchestration/OUC-001-branch-rewinding/README.md) — The orchestration that uses branch rewind
