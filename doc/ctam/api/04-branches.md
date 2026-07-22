# Branch Endpoints

Branch endpoints manage the branch lifecycle: listing, creating, and querying individual branches.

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
      "parent_key": 0,
      "orphan": false,
      "cxor_count": 5
    },
    {
      "key": 2,
      "name": null,
      "parent_key": 0,
      "orphan": false,
      "cxor_count": 0
    }
  ]
}
```

### Response Fields

- **branches** (array) — List of all branches
  - **key** (integer) — Unique branch identifier
  - **name** (string or null) — Optional human-readable name
  - **parent_key** (integer) — Parent branch key; typically 0 (trunk)
  - **orphan** (boolean) — Whether branch is orphaned (parent is no longer the trunk)
  - **cxor_count** (integer) — Number of CXOR operations performed on this branch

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

**Note:** This endpoint does not accept a request body. It creates a new branch from the current trunk with no optional parameters.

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

- **Parent:** New branch's parent is the current trunk generation (`trunk_key`)
- **Orphan status:** Initially `false` (parent is trunk)
- **Name:** Always `null`; this endpoint takes no body. Use `POST /branches/{key}/clone` or the
  crypto endpoints' `branch_name` to get a named branch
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
  "parent_key": 0,
  "orphan": false,
  "cxor_count": 5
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
- Branches do **not** survive a commit, rewind, reset, or state load: all four clear the branch
  registry (a commit consumes every branch, not just the committed one)
- Orphaned branches remain queryable but cannot be committed to the trunk
- The trunk is not listed in `/branches` responses; use `/status` for `trunk_key`
- Branch keys are unique within the machine instance and are reused after the registry is
  cleared (allocation restarts from `1`)

## Related

- [Branch Operations](05-branch-operations.md) — CXOR and commit operations
- [Crypto](06-crypto.md) — CTA-SHA256 with branch management
- [Data Models](08-data-models.md) — Complete DTO schemas
