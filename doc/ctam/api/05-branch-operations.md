# Branch Operations

Advanced operations on branches: CXOR transformations and committing changes to the trunk.

## POST /branches/{key}/cxor

Perform a CXOR transformation on a branch.

CXOR (Context XOR) is a primitive that XORs hex-encoded data blocks against a branch's bitspace, updating the branch state.

### Request

```
POST /branches/{key}/cxor
Content-Type: application/json
```

**Path Parameters:**
- **key** (integer) — Branch key to transform

**Body:**
```json
{
  "context_size": 27,
  "stream": ["aabbccdd", "11223344", "ffeeddcc"]
}
```

### Request Fields

- **context_size** (integer, required) — Must match the machine's current context size
- **stream** (array of strings, required) — Hex-encoded blocks to XOR in sequence
  - Each string is a hex representation of a byte sequence
  - Blocks are XORed in order against the branch's bitspace
  - No size limit per block, but reasonable sizes recommended
- **expect_height** / **expect_block_hash** (optional, both or neither) — assert the trunk
  generation this stream was built for; `409` if the trunk has moved. See
  [Tip preconditions](02-auth-errors.md#tip-preconditions)

An explicitly **orphaned** branch is refused with `409`, because its overlay is a diff against a
trunk generation that no longer exists. Orphan state is persisted and is not inferred solely
from `parent_trunk_hash`/`trunk_hash` equality at every guard. The branch is left in place; release it with
`DELETE /branches/{key}`.

### Response

**Status:** 200 OK

```json
{
  "context_size": 27,
  "branch_key": 1,
  "branch_name": "experiment-1",
  "branch_cxor_count": 6,
  "result": "1122334455667788"
}
```

### Response Fields

- **context_size** (integer) — Context size used (echoed from request)
- **branch_key** (integer) — Key of the branch (echoed from request)
- **branch_name** (string or null) — Name of the branch (if set)
- **branch_cxor_count** (integer) — Updated CXOR operation count (incremented)
- **result** (string) — Result as hex-encoded string

### Behavior

- **Single aggregated pass:** All `stream` entries are concatenated and fed through CXOR as one
  contiguous byte sequence, so the sliding context window carries across block boundaries within
  a request. Sending `["aabb", "ccdd"]` is equivalent to sending `["aabbccdd"]`
- **Continuity across requests:** The branch remembers its window seed (`last_ctx_seed`), so
  consecutive requests chain as if they were one stream
- **Result length:** `result` is exactly as long as the concatenated input
- **Trunk is read-only:** CXOR mutates only the branch overlay, which stores just the bits that
  differ from the trunk
- **CXOR count:** Incremented by exactly 1 per request, regardless of how many `stream` entries
  it contained
- **Persistence:** The branch is updated **in memory only**. Nothing is written to disk until a
  commit, resize, rewind, or explicit `POST /admin/state/save`

### Error Cases

| Status | Scenario                                            |
| ------ | --------------------------------------------------- |
| 404    | Branch does not exist                               |
| 409    | Branch is explicitly orphaned                        |
| 422    | Context size mismatch                               |
| 422    | Invalid hex in stream                               |
| 422    | Context size >= `usize::BITS` (validation error)   |

**Error Response Example:**
```json
{
  "type": "about:blank",
  "title": "Unprocessable Entity",
  "status": 422,
  "code": "context-size-mismatch",
  "detail": "context_size mismatch: got 16, expected 20"
}
```

### Validation Rules

- **context_size** must equal machine's current context size
- **context_size** must be < `usize::BITS` (typically 64)
- **stream** must contain valid hex strings (0-9, a-f, A-F, case-insensitive)

### Use Cases

- Transform branch state incrementally
- Perform multiple operations in a sequence
- Accumulate changes before committing to trunk
- Experiment with different transformation sequences

### Example

XOR branch 1 with two hex blocks:

```bash
curl -X POST http://127.0.0.1:8080/branches/1/cxor \
  -H "Content-Type: application/json" \
  -d '{
    "context_size": 27,
    "stream": ["aabbccdd", "11223344"]
  }'
```

Response:
```json
{
  "context_size": 27,
  "branch_key": 1,
  "branch_name": null,
  "branch_cxor_count": 1,
  "result": "bbaabbff"
}
```

---

## POST /branches/{key}/commit

Commit a branch into the trunk.

The branch overlay is XORed into the trunk, the branch key becomes the new trunk generation, and
the branch registry is cleared.

### Request

```
POST /branches/{key}/commit
```

**Path Parameters:**
- **key** (integer) — Branch key to commit

Optional JSON request body:

```json
{
  "bng_height": 7,
  "bng_block_hash": "00000000000000000000000000000000000000000000000000000000000000cc"
}
```

Both BNG fields must be supplied **together** or both omitted; `bng_block_hash` must be a
64-character hex string (it is lowercased before storage). If the body is omitted entirely, CTAM
commits the branch and clears any BNG checkpoint metadata for the new trunk.

**Committing an ordinary branch without checkpoint metadata also clears the retained rewind
history**, because the trunk mutates without a replayable undo record. Callers that intend to
retain a rewind runway must always commit ordinary branches with `bng_height` +
`bng_block_hash`.

If `/status.pending_context_resizes` is nonzero, checkpoint metadata is mandatory: the commit
must attach those prepared resize transitions to a named child checkpoint. Omitting the body is
atomically rejected with `409`; it does not clear the pending transitions or journal.

A branch created by [`POST /branches/{key}/rewind`](04-branches.md#post-brancheskeyrewind)
carries persisted provenance. If it is untouched and committed without a body, CTAM performs a
pure pop. If it has been hashed/CXORed, the body is required and describes the new replacement
tip. CTAM then pops the replaced suffix and appends a new replacement operand relative to the
rewind base, so the new tip remains rewindable. A dirty rewind commit without both fields is
atomically rejected as `409 reorg-metadata-required`. Rewind-aware commits are blocked while a
mining job is running.

### Response

**Status:** 200 OK

```json
{
  "status": "committed"
}
```

### Response Fields

- **status** (string) — Always `"committed"` on success

### Behavior

- **Promotion:** The branch overlay is XORed into the trunk (`trunk = trunk XOR branch`)
- **Trunk key:** Updated to the committed branch's key, becoming the new trunk generation
- **Seed promotion:** The branch's sliding-window seed becomes the trunk's `prev_ctx_seed`
- **Branch registry cleared:** **All** branches are dropped, not only the committed one. Any
  work in progress on sibling branches is lost
- **BNG checkpoint:** If `bng_height` and `bng_block_hash` are provided together, `/status`
  reports them as the block represented by the new trunk, and the committed branch is pushed
  onto the rewind stack (bounded by `rewind_history_depth`, default 288, oldest evicted first)
- **Persistence:** A checkpoint is written best-effort. A commit is never rejected for an I/O
  failure — BNG has already accepted the winner — but the failure is recorded and surfaces as
  `state_in_sync: false` on `/status` and `last_save_error` on `GET /admin/state`

### Error Cases

| Status | Scenario                                                        |
| ------ | --------------------------------------------------------------- |
| 409    | Branch does not exist                                            |
| 409    | Branch is explicitly orphaned                                     |
| 409    | Dirty rewind branch is missing replacement tip metadata            |
| 409    | Rewind provenance/history is invalid or unavailable                |
| 409    | Pending context resizes exist but checkpoint metadata was omitted   |
| 409    | A mining job is running during a rewind-aware commit               |
| 422    | Only one of `bng_height` / `bng_block_hash` was supplied          |
| 422    | `bng_block_hash` is not a 64-character hex string                 |

Note that a missing branch is reported as **409 Conflict** here, not 404 — this endpoint maps
every failure from the commit path onto `Conflict`.

**Error Response Example:**
```json
{
  "type": "about:blank",
  "title": "Conflict",
  "status": 409,
  "code": "branch-orphaned",
  "detail": "Branch is orphaned; cannot commit"
}
```

### Constraints

- **Orphan branches:** Cannot commit an orphaned branch
- **Only one trunk:** Only one branch can be the trunk at a time

### Use Cases

- Finalize a transformation sequence
- Switch to a different branch as the new trunk
- Complete an experimental workflow

### Example

Commit branch 1:

```bash
curl -X POST http://127.0.0.1:8080/branches/1/commit
```

Response:
```json
{
  "status": "committed"
}
```

---

## Common Workflows

### 1. Create, Transform, and Commit

```bash
# Create branch
BRANCH=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)
echo "Created branch: $BRANCH"

# Perform CXOR transformation
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
  -H "Content-Type: application/json" \
  -d '{
    "context_size": 27,
    "stream": ["deadbeef", "cafebabe"]
  }' | jq .result

# Commit to trunk
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/commit | jq .status
echo "Branch $BRANCH committed"
```

### 2. Multi-Step Transformations

```bash
# Create branch
BRANCH=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)

# Step 1
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
  -H "Content-Type: application/json" \
  -d '{
    "context_size": 27,
    "stream": ["ffffffff"]
  }' | jq '.branch_cxor_count'

# Step 2
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
  -H "Content-Type: application/json" \
  -d '{
    "context_size": 27,
    "stream": ["00000000"]
  }' | jq '.branch_cxor_count'

# ... more steps ...

# Commit when ready
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/commit
```

### 3. Parallel Experiments (Clone and Commit)

```bash
# Clone from current trunk
BRANCH=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)

# Experiment A
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
  -H "Content-Type: application/json" \
  -d '{
    "context_size": 27,
    "stream": ["aabbccdd"]
  }' > /tmp/result-a.json

# Experiment B: Clone original and try different path
BRANCH_B=$(curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/clone | jq .new_branch_key)
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH_B/cxor \
  -H "Content-Type: application/json" \
  -d '{
    "context_size": 27,
    "stream": ["11223344"]
  }' > /tmp/result-b.json

# Compare results and commit the better one
# (compare logic omitted)
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/commit
```

### 4. Track CXOR Operations

```bash
# Create and transform
BRANCH=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)

# Multiple operations
for i in {1..5}; do
  RESULT=$(curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
    -H "Content-Type: application/json" \
    -d '{
      "context_size": 27,
      "stream": ["'$(printf %08x $i)'"]
    }')
  
  COUNT=$(echo $RESULT | jq .branch_cxor_count)
  echo "Operation $i: CXOR count = $COUNT"
done
```

---

## State Semantics

### Before Commit

- Branch state is separate from trunk state
- Operations on the branch do not affect other branches or trunk
- Branch can be queried and transformed independently

### After Commit

- The branch overlay is folded into the trunk and `trunk_hash` chains a new value
- The branch registry is emptied; the old trunk is *not* retained as a branch
- New branches created afterwards take the new `trunk_hash` as their parent

### Rollback

Committed blocks are undone by creating an empty branch, calling
[`POST /branches/{key}/rewind`](04-branches.md#post-brancheskeyrewind), and committing it
untouched without metadata. The first call is non-destructive; the inferred pure-pop commit XORs
the collapsed operand into the trunk and removes the selected journal entries. A mutated rewind
branch instead requires replacement-tip metadata and creates a rewindable replacement operand.

Two constraints apply:

1. Only commits made **with** `bng_height` + `bng_block_hash` are retained as rewind operands;
   a commit without them clears the rewind stack.
2. The runway is bounded by `rewind_history_depth` (default 288) and backing retention. Check
   live `rewind_usable_depth` from `GET /status` before attempting a jump; deeper jumps require
   `POST /admin/reset` followed by replay.

---

## Performance Notes

- CXOR operations are synchronous and cost one pass per input **bit**; large streams take time
- CXOR and commit both take the machine write lock, so they serialize against all other requests
- Commit cost is proportional to the committed branch's overlay size, plus a checkpoint write
- No streaming response; the full result is computed before responding

## Related

- [Branches](04-branches.md) — Branch lifecycle and querying
- [Crypto](06-crypto.md) — CTA-SHA256 with CXOR integration
- [Data Models](08-data-models.md) — Complete DTO schemas
- [State algebra](../state-algebra.md) — CXOR, seed continuation, and what commit does to the trunk
