# API Examples

Practical examples for common workflows using the CTAM REST API.

## Prerequisites

- CTAM server running on `http://127.0.0.1:8080`
- `curl` and `jq` installed for JSON processing
- Hex encoding/decoding tools (built-in or via `xxd`)

Most request bodies must echo the live context size, so start every session with:

```bash
CTX=$(curl -s http://127.0.0.1:8080/status | jq .context_size)
```

Use `$CTX` for `context_size` (CXOR) and `context_size_difficulty` (crypto and mining). Both are
rejected with `422` when they disagree with the live value. The examples below use the default
of `27`; substitute `$CTX` if your machine is running at a different size.

## Basic Examples

### 1. Check Server Health

```bash
# Simple health check
curl http://127.0.0.1:8080/health

# Pretty-print JSON
curl http://127.0.0.1:8080/health | jq .

# Extract single field
curl -s http://127.0.0.1:8080/health | jq .context_size
```

### 2. Get Full Status

```bash
curl http://127.0.0.1:8080/status | jq .
```

Output:
```json
{
  "ctam_version": "0.7.2",
  "status": "running",
  "context_size": 27,
  "trunk_hash": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
  "network_s0_hash": "d0b3eb3254f24b7f2854fe9c63614f8bf08009f825f48ab7c5462f9f36034ac7",
  "bng_height": null,
  "bng_block_hash": null,
  "branch_count": 0,
  "min_context_size": 27,
  "resize_mode": "synchronous-blocking",
  "resize_seed_blob_sha256": "b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1",
  "seed_empty_trunk": true,
  "resize_seed_blob_size_bytes": 16777216,
  "persisted_height": null,
  "persisted_block_hash": null,
  "state_in_sync": true
}
```

### 3. List All Branches

```bash
curl http://127.0.0.1:8080/branches | jq .
```

Output:
```json
{
  "branches": []
}
```

---

## Branch Lifecycle Examples

### 1. Create a New Branch

```bash
curl -X POST http://127.0.0.1:8080/branches | jq .
```

Output:
```json
{
  "new_branch_key": 1
}
```

Store the branch key for later operations:
```bash
BRANCH=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)
echo "Created branch: $BRANCH"
```

### 2. Query Branch Details

```bash
BRANCH=1
curl http://127.0.0.1:8080/branches/$BRANCH | jq .
```

Output:
```json
{
  "key": 1,
  "name": null,
  "parent_trunk_hash": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
  "orphan": false,
  "cxor_count": 0
}
```

### 3. Clone a Branch

```bash
SOURCE_BRANCH=1
curl -X POST http://127.0.0.1:8080/branches/$SOURCE_BRANCH/clone \
  -H "Content-Type: application/json" \
  -d '{"name": "backup-of-branch-1"}' | jq .
```

Output:
```json
{
  "new_branch_key": 2
}
```

---

## CXOR Transformation Examples

### 1. Simple CXOR Operation

```bash
BRANCH=1
curl -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
  -H "Content-Type: application/json" \
  -d '{
    "context_size": 27,
    "stream": ["deadbeef"]
  }' | jq .
```

Output:
```json
{
  "context_size": 27,
  "branch_key": 1,
  "branch_name": null,
  "branch_cxor_count": 1,
  "result": "de01d00d"
}
```

### 2. Multiple CXOR Blocks in One Operation

```bash
BRANCH=1
curl -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
  -H "Content-Type: application/json" \
  -d '{
    "context_size": 27,
    "stream": ["aabbccdd", "11223344", "ffeeddcc"]
  }' | jq .result
```

### 3. Verify CXOR Count Increments

```bash
BRANCH=1

# First CXOR
BEFORE=$(curl -s http://127.0.0.1:8080/branches/$BRANCH | jq .cxor_count)
echo "CXOR count before: $BEFORE"

# Perform CXOR
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
  -H "Content-Type: application/json" \
  -d '{
    "context_size": 27,
    "stream": ["aabbccdd"]
  }' > /dev/null

# Check count after
AFTER=$(curl -s http://127.0.0.1:8080/branches/$BRANCH | jq .cxor_count)
echo "CXOR count after: $AFTER"
```

---

## Commit Examples

### 1. Create, Transform, and Commit

```bash
#!/bin/bash

# Create branch
BRANCH=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)
echo "Created branch: $BRANCH"

# Perform CXOR transformation
RESULT=$(curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
  -H "Content-Type: application/json" \
  -d '{
    "context_size": 27,
    "stream": ["deadbeef", "cafebabe"]
  }' | jq .result)
echo "Transformation result: $RESULT"

# Commit branch
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/commit | jq .status
echo "Branch $BRANCH committed"

# Verify trunk key changed
STATUS=$(curl -s http://127.0.0.1:8080/status | jq .)
echo "New status: $STATUS"
```

### 2. Multi-Step Transformation

```bash
#!/bin/bash

BRANCH=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)
echo "Starting payload on branch: $BRANCH"

# Step 1: Initial CXOR
echo "Step 1: Initial CXOR"
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
  -H "Content-Type: application/json" \
  -d '{
    "context_size": 27,
    "stream": ["ffffffff"]
  }' | jq '.result, .branch_cxor_count'

# Step 2: Second CXOR
echo "Step 2: Second CXOR"
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
  -H "Content-Type: application/json" \
  -d '{
    "context_size": 27,
    "stream": ["00000000"]
  }' | jq '.result, .branch_cxor_count'

# Step 3: Third CXOR
echo "Step 3: Third CXOR"
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
  -H "Content-Type: application/json" \
  -d '{
    "context_size": 27,
    "stream": ["aabbccdd"]
  }' | jq '.result, .branch_cxor_count'

# Commit when ready
echo "Committing branch"
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/commit
```

---

## Crypto Examples

### 1. Standard SHA-256 Hash (No Injections)

```bash
CTX=$(curl -s http://127.0.0.1:8080/status | jq .context_size)
MESSAGE="Hello, CTAM!"
MESSAGE_HEX=$(echo -n "$MESSAGE" | xxd -p -c 256)

curl -X POST http://127.0.0.1:8080/crypto/cta_sha256 \
  -H "Content-Type: application/json" \
  -d "{
    \"payload_hex\": \"$MESSAGE_HEX\",
    \"context_size_difficulty\": $CTX,
    \"injection_rounds_difficulty\": 0
  }" | jq .digest_hex
```

### 2. SHA-256 with Context Injection

```bash
#!/bin/bash

CTX=$(curl -s http://127.0.0.1:8080/status | jq .context_size)

# Create and setup a branch
BRANCH=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)
echo "Using branch: $BRANCH"

# Perform CXOR operations to create context
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
  -H "Content-Type: application/json" \
  -d '{
    "context_size": 27,
    "stream": ["deadbeef", "cafebabe"]
  }' > /dev/null

# Hash with context injection from branch
DIGEST=$(curl -s -X POST http://127.0.0.1:8080/crypto/cta_sha256 \
  -H "Content-Type: application/json" \
  -d "{
    \"payload_hex\": \"48656c6c6f\",
    \"context_size_difficulty\": $CTX,
    \"injection_rounds_difficulty\": 4,
    \"clone_from\": $BRANCH,
    \"keep_branch\": false
  }" | jq .digest_hex)

echo "Hash with injection rounds: $DIGEST"
```

### 3. Hash with Custom Initial State

```bash
CTX=$(curl -s http://127.0.0.1:8080/status | jq .context_size)

# Use output from one hash as input to another
FIRST_HASH=$(curl -s -X POST http://127.0.0.1:8080/crypto/cta_sha256 \
  -H "Content-Type: application/json" \
  -d "{
    \"payload_hex\": \"68656c6c6f\",
    \"context_size_difficulty\": $CTX,
    \"injection_rounds_difficulty\": 0
  }" | jq -r .digest_hex)

echo "First hash: $FIRST_HASH"

# Use as initial state for second hash
SECOND_HASH=$(curl -s -X POST http://127.0.0.1:8080/crypto/cta_sha256 \
  -H "Content-Type: application/json" \
  -d "{
    \"payload_hex\": \"776f726c64\",
    \"initial_state_hex\": \"$FIRST_HASH\",
    \"context_size_difficulty\": $CTX,
    \"injection_rounds_difficulty\": 0
  }" | jq -r .digest_hex)

echo "Chained hash: $SECOND_HASH"
```

### 4. Preserve Branch After Hash

```bash
CTX=$(curl -s http://127.0.0.1:8080/status | jq .context_size)

curl -s -X POST http://127.0.0.1:8080/crypto/cta_sha256 \
  -H "Content-Type: application/json" \
  -d "{
    \"payload_hex\": \"7465737464617461\",
    \"context_size_difficulty\": $CTX,
    \"injection_rounds_difficulty\": 8,
    \"keep_branch\": true,
    \"branch_name\": \"preserved_for_analysis\"
  }" | jq .
```

Output:
```json
{
  "digest_hex": "...",
  "branch_key": 5,
  "branch_kept": true,
  "injection_rounds_difficulty": 8,
  "rounds": 64
}
```

Query the preserved branch later:
```bash
curl http://127.0.0.1:8080/branches/5 | jq .
```

### 5. Start and Poll a Mining Job

```bash
#!/bin/bash

CONTEXT_SIZE=$(curl -s http://127.0.0.1:8080/status | jq .context_size)
WORK_HEX="1111111111111111111111111111111100000000"

JOB_ID=$(curl -s -X POST http://127.0.0.1:8080/mining \
  -H "Content-Type: application/json" \
  -d "{
    \"payload_hex\": \"$WORK_HEX\",
    \"nonce_offset\": 16,
    \"nonce_start\": 0,
    \"nonce_end\": 100000,
    \"energy_difficulty\": 545259519,
    \"context_size_difficulty\": $CONTEXT_SIZE,
    \"injection_rounds_difficulty\": 0,
    \"keep_branch\": false
  }" | jq -r .job_id)

echo "Started mining job: $JOB_ID"

while true; do
  JOB=$(curl -s http://127.0.0.1:8080/mining/$JOB_ID)
  STATUS=$(echo "$JOB" | jq -r .status)
  ATTEMPTS=$(echo "$JOB" | jq .attempts)
  echo "status=$STATUS attempts=$ATTEMPTS"

  if [ "$STATUS" != "running" ]; then
    echo "$JOB" | jq .
    break
  fi

  sleep 1
done
```

### 6. Stop a Running Mining Job

```bash
JOB_ID=1

curl -s -X POST http://127.0.0.1:8080/mining/$JOB_ID/stop \
  -H "Content-Type: application/json" \
  -d '{}' | jq .

curl -s http://127.0.0.1:8080/mining/$JOB_ID | jq .
```

---

## Admin & State Examples

### 1. Reset to a Clean Baseline

```bash
curl -s -X POST http://127.0.0.1:8080/admin/reset \
  -H "Content-Type: application/json" \
  -d '{"context_size": 27, "bng_height": null, "bng_block_hash": null}' | jq .
```

Both BNG fields must be `null`. Reset clears branches, mining jobs, rewind history, and the
checkpoint metadata — and deliberately does **not** write a new checkpoint to disk.

### 2. Commit a Block, Then Undo It

```bash
#!/bin/bash
CTX=$(curl -s http://127.0.0.1:8080/status | jq .context_size)
HASH_1="00000000000000000000000000000000000000000000000000000000000000a1"
HASH_2="00000000000000000000000000000000000000000000000000000000000000a2"

# Commit height 1, then height 2 — always with checkpoint metadata, otherwise
# the rewind history is cleared.
for H in 1:$HASH_1 2:$HASH_2; do
  HEIGHT=${H%%:*}; HASH=${H##*:}
  BRANCH=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)
  curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
    -H "Content-Type: application/json" \
    -d "{\"context_size\": $CTX, \"stream\": [\"deadbeef\"]}" > /dev/null
  curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/commit \
    -H "Content-Type: application/json" \
    -d "{\"bng_height\": $HEIGHT, \"bng_block_hash\": \"$HASH\"}" | jq -r .status
done

# How far back can the live machine go? rewind_oldest_height is null both for an
# empty runway and for a runway whose floor is S0; rewind_can_reach_s0 separates them.
curl -s http://127.0.0.1:8080/status |
  jq '{bng_height, rewind_depth, rewind_usable_depth, rewind_oldest_height, rewind_can_reach_s0}'

# Materialise height 1 without touching the live trunk.
REWIND_BRANCH=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)
curl -s -X POST http://127.0.0.1:8080/branches/$REWIND_BRANCH/rewind \
  -H "Content-Type: application/json" \
  -d "{
    \"tip_height\": 2,
    \"tip_block_hash\": \"$HASH_2\",
    \"tip_context_size\": $CTX,
    \"back_to_height\": 1,
    \"back_to_block_hash\": \"$HASH_1\",
    \"back_to_context_size\": $CTX,
    \"num_of_commits\": 1
  }" | jq '{status, back_to_height, overlay_entries, rewind_depth}'

# Move the live trunk to height 1 with an untouched rewind branch (pure pop).
curl -s -X POST http://127.0.0.1:8080/branches/$REWIND_BRANCH/commit | jq .status

# Undo the remaining commit too: null back_to_* names S0, the state before the
# first committed block. num_of_commits, if sent, must equal the whole retained
# depth. Committing this branch untouched leaves the machine where a reset at
# this context size would -- same bits, same seed, same trunk_hash, bng_* null.
S0_BRANCH=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)
curl -s -X POST http://127.0.0.1:8080/branches/$S0_BRANCH/rewind \
  -H "Content-Type: application/json" \
  -d "{
    \"tip_height\": 1,
    \"tip_block_hash\": \"$HASH_1\",
    \"tip_context_size\": $CTX,
    \"back_to_height\": null,
    \"back_to_block_hash\": null,
    \"back_to_context_size\": $CTX,
    \"num_of_commits\": 1
  }" | jq '{status, back_to_height, overlay_entries, rewind_depth}'
curl -s -X POST http://127.0.0.1:8080/branches/$S0_BRANCH/commit | jq .status
curl -s http://127.0.0.1:8080/status |
  jq '{bng_height, rewind_depth, rewind_can_reach_s0, s0: (.trunk_hash == .network_s0_hash)}'
```

### 3. Choose Rewind vs. Reset Before Paying for Either

Use live `GET /status` to plan a rewind. Compare the gap against `rewind_usable_depth`; raw
`rewind_depth` and `GET /admin/state` describe retained in-memory and persisted counts,
respectively, but are not the accepted live runway.

```bash
STATE=$(curl -s http://127.0.0.1:8080/status)
CTAM_HEIGHT=$(echo "$STATE" | jq .bng_height)
DEPTH=$(echo "$STATE" | jq .rewind_usable_depth)
BNG_TIP=812340   # from your chain client

if [ "$CTAM_HEIGHT" -eq "$BNG_TIP" ]; then
  echo "aligned; nothing to do"
elif [ "$CTAM_HEIGHT" -lt "$BNG_TIP" ]; then
  echo "behind; replay forward with /branches/{key}/commit"
elif [ $((CTAM_HEIGHT - BNG_TIP)) -le "$DEPTH" ]; then
  echo "ahead and covered; create branch, POST /branches/{key}/rewind, then commit"
else
  echo "ahead beyond the retained runway; POST /admin/reset then replay"
fi
```

### 4. Force a Checkpoint and Check Durability

```bash
# Force a durable write-through checkpoint.
curl -s -X POST http://127.0.0.1:8080/admin/state/save \
  -H "Content-Type: application/json" \
  -d '{"fsync": true}' | jq '{status, generation, bytes_written}'

# Did the last automatic persist fail?
curl -s http://127.0.0.1:8080/admin/state | jq '{in_sync, last_save_error}'
```

Unlike the commit path — which cannot reject a commit BNG has already accepted — an I/O failure
here is returned to the caller as `503`.

### 5. Load a Pre-baked Checkpoint Into a Running Daemon

Requires the daemon to have been started with `--state-load-root` covering the source path.

```bash
curl -s -X POST http://127.0.0.1:8080/admin/state/load \
  -H "Content-Type: application/json" \
  -d '{
    "path": "/var/lib/ctam/baked",
    "expect_height": 812345,
    "expect_block_hash": "00000000000000000002...",
    "force": false
  }' | jq '{status, new_height, context_size_changed}'
```

Fails closed — on `403`, `404`, `409`, or `422` the running machine is untouched. Watch
`context_size_changed`: a load adopts the *stored* context size, invalidating in-flight work.

---

## Advanced Workflows

### 1. Parallel Experiments with Branches

```bash
#!/bin/bash

# Start with trunk
echo "Starting parallel experiments"

# Experiment A
BRANCH_A=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH_A/cxor \
  -H "Content-Type: application/json" \
  -d '{"context_size": 27, "stream": ["aabbccdd"]}' > /tmp/exp-a.json
RESULT_A=$(jq .result /tmp/exp-a.json)

# Experiment B: Clone original branch to try different path
BRANCH_B=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH_B/cxor \
  -H "Content-Type: application/json" \
  -d '{"context_size": 27, "stream": ["11223344"]}' > /tmp/exp-b.json
RESULT_B=$(jq .result /tmp/exp-b.json)

echo "Experiment A result: $RESULT_A"
echo "Experiment B result: $RESULT_B"

# Choose and commit the better one
echo "Committing experiment A"
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH_A/commit
```

### 2. Batch Operations

```bash
#!/bin/bash

# Process multiple inputs
declare -a INPUTS=("aabbccdd" "11223344" "ffeeddcc" "deadbeef")

for INPUT in "${INPUTS[@]}"; do
  BRANCH=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)
  
  RESULT=$(curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
    -H "Content-Type: application/json" \
    -d "{
      \"context_size\": 27,
      \"stream\": [\"$INPUT\"]
    }" | jq .result)
  
  echo "Input: $INPUT, Branch: $BRANCH, Result: $RESULT"
done
```

### 3. Monitor System During Heavy Load

```bash
#!/bin/bash

# Monitor branch count and context size while operations run
for i in {1..10}; do
  STATUS=$(curl -s http://127.0.0.1:8080/status)
  BRANCH_COUNT=$(echo $STATUS | jq .branch_count)
  CONTEXT_SIZE=$(echo $STATUS | jq .context_size)
  
  echo "[$i] Branches: $BRANCH_COUNT, Context Size: $CONTEXT_SIZE"
  
  # Create and transform branch
  curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key | \
  xargs -I {} curl -s -X POST http://127.0.0.1:8080/branches/{}/cxor \
    -H "Content-Type: application/json" \
    -d '{"context_size": 27, "stream": ["deadbeef"]}' > /dev/null
  
  sleep 1
done
```

---

## Error Handling Examples

### 1. Handle Invalid Branch Key

```bash
RESPONSE=$(curl -s -X POST http://127.0.0.1:8080/branches/99999/cxor \
  -H "Content-Type: application/json" \
  -d '{"context_size": 27, "stream": ["aabbccdd"]}')

STATUS=$(echo $RESPONSE | jq .status)
if [ "$STATUS" = "404" ]; then
  echo "Error: Branch not found"
  DETAIL=$(echo $RESPONSE | jq .detail)
  echo "Details: $DETAIL"
fi
```

### 2. Handle Context Size Mismatch

```bash
# First check context size
CONTEXT=$(curl -s http://127.0.0.1:8080/status | jq .context_size)
echo "Current context size: $CONTEXT"

# Now use it
BRANCH=1
curl -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
  -H "Content-Type: application/json" \
  -d "{
    \"context_size\": $CONTEXT,
    \"stream\": [\"aabbccdd\"]
  }"
```

### 3. Catch and Log Errors

```bash
#!/bin/bash

RESPONSE=$(curl -s -w "\n%{http_code}" -X POST http://127.0.0.1:8080/branches/1/cxor \
  -H "Content-Type: application/json" \
  -d '{"context_size": 27, "stream": ["aabbccdd"]}')

HTTP_CODE=$(echo "$RESPONSE" | tail -1)
BODY=$(echo "$RESPONSE" | head -1)

if [ "$HTTP_CODE" != "200" ]; then
  echo "Error (HTTP $HTTP_CODE):"
  echo $BODY | jq .detail
  exit 1
fi

echo "Success: $(echo $BODY | jq .result)"
```

---

## Performance Tips

### 1. Use jq for Filtering

Instead of parsing manually:
```bash
# Good: Use jq to extract only what you need
curl -s http://127.0.0.1:8080/branches | jq '.branches[] | select(.orphan == false) | .key'

# Less efficient: Fetch and parse multiple times
curl -s http://127.0.0.1:8080/branches | grep -o '"key":[0-9]*'
```

### 2. Batch Related Operations

```bash
# Create a branch and immediately perform operations without intermediate queries
BRANCH=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
  -H "Content-Type: application/json" \
  -d '{...}'
```

### 3. Avoid Redundant Status Queries

```bash
# Store status once
STATUS=$(curl -s http://127.0.0.1:8080/status)
CONTEXT_SIZE=$(echo $STATUS | jq .context_size)
TRUNK_HASH=$(echo $STATUS | jq -r .trunk_hash)

# Reuse values instead of querying again
curl -s -X POST http://127.0.0.1:8080/branches/1/cxor \
  -H "Content-Type: application/json" \
  -d "{
    \"context_size\": $CONTEXT_SIZE,
    \"stream\": [\"aabbccdd\"]
  }"
```

---

## Debugging Tips

### 1. Verbose Curl Output

```bash
# See full HTTP request/response headers
curl -v http://127.0.0.1:8080/status
```

### 2. Pretty-Print JSON Responses

```bash
# Use jq for formatting
curl -s http://127.0.0.1:8080/status | jq . --color-output

# Pretty print and save to file
curl -s http://127.0.0.1:8080/status | jq . > status.json
```

### 3. Check Content-Type

```bash
# View response headers
curl -i http://127.0.0.1:8080/health

# Extract content-type
curl -s -w "%{content_type}\n" -o /dev/null http://127.0.0.1:8080/health
```

### 4. Test with Different Context Sizes

```bash
# Resize context (must stay >= the protocol floor of 27)
curl -s -X POST http://127.0.0.1:8080/admin/context-size \
  -H "Content-Type: application/json" \
  -d '{"context_size": 28}' | jq .

# Verify
curl -s http://127.0.0.1:8080/status | jq .context_size
```

---

## Related

- [Admin Endpoints](03-admin.md) — Admin operations
- [Branch Endpoints](04-branches.md) — Branch management
- [Branch Operations](05-branch-operations.md) — CXOR and commits
- [Crypto Endpoints](06-crypto.md) — CTA-SHA256 hashing
- [Mining Endpoints](07-mining.md) — Job-oriented nonce search
- [Data Models](08-data-models.md) — Request/response schemas
