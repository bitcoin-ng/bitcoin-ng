# Data Models

Complete reference for all request and response data transfer objects (DTOs) used in the CTAM REST API.

## Admin DTOs

### HealthResponse

Minimal server health response.

```json
{
  "test": "ok",
  "context_size": 27
}
```

| Field          | Type    | Description                               |
| -------------- | ------- | ----------------------------------------- |
| test           | string  | Status indicator; always "ok" if running  |
| context_size   | integer | Current context size exponent             |

---

### MachineStatus

Comprehensive machine status.

```json
{
  "ctam_version": "0.7.2",
  "status": "running",
  "context_size": 27,
  "trunk_hash": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
  "network_s0_hash": "d0b3eb3254f24b7f2854fe9c63614f8bf08009f825f48ab7c5462f9f36034ac7",
  "bng_height": null,
  "bng_block_hash": null,
  "branch_count": 5,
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

| Field                      | Type    | Description                                      |
| -------------------------- | ------- | ------------------------------------------------ |
| ctam_version               | string  | CTAM version (e.g., "0.7.2")                     |
| status                     | string  | Machine status; always "running"                 |
| context_size               | integer | Current context size exponent                    |
| trunk_hash                 | string  | 32-byte trunk identity, 64-char lowercase hex. Moves with the chain |
| network_s0_hash            | string  | 32-byte **network** identity (`S0`), 64-char lowercase hex. A per-network constant; invariant across resize, commit, reset and restart |
| bng_height                 | integer|null | BNG block height represented by the current trunk checkpoint |
| bng_block_hash             | string|null | BNG block hash represented by the current trunk checkpoint |
| branch_count               | integer | Number of active branches                        |
| min_context_size           | integer | Protocol floor for accepted resize requests      |
| resize_mode                | string  | Current resize mode (`synchronous-blocking`)     |
| seed_empty_trunk           | boolean | Whether a fresh trunk is blob-seeded; an input to `network_s0_hash` |
| resize_seed_blob_sha256    | string  | SHA256 digest of the configured resize seed blob |
| resize_seed_blob_size_bytes| integer | Size of the configured resize seed blob in bytes |
| persisted_height           | integer|null | Checkpoint height a restart would come back at |
| persisted_block_hash       | string|null | Checkpoint hash a restart would come back at |
| state_in_sync              | boolean | `false` when the live trunk is ahead of disk (a persist failed) |

---

### ResetRequest

Request body for `POST /admin/reset`. Required — the endpoint has no default body.

```json
{
  "context_size": 27,
  "bng_height": null,
  "bng_block_hash": null
}
```

| Field          | Type         | Description                                                |
| -------------- | ------------ | ---------------------------------------------------------- |
| context_size   | integer      | Target live context size exponent (>= 27, < `usize::BITS`)  |
| bng_height     | integer\|null | Must be `null`; reserved for a future restore flow          |
| bng_block_hash | string\|null  | Must be `null`; reserved for a future restore flow          |

---

### ResetResponse

```json
{
  "status": "reset",
  "context_size": 27,
  "trunk_hash": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
  "bng_height": null,
  "bng_block_hash": null,
  "branch_count": 0
}
```

| Field          | Type         | Description                                          |
| -------------- | ------------ | ---------------------------------------------------- |
| status         | string       | Always `"reset"` on success                          |
| context_size   | integer      | Live context size after the reset                    |
| trunk_hash     | string       | The reset origin for the reset `context_size` — see below |
| bng_height     | integer\|null | Always `null` after a reset                          |
| bng_block_hash | string\|null  | Always `null` after a reset                          |
| branch_count   | integer      | Always `0` — reset clears the branch registry        |

---

### RewindBranchRequest

Request body for `POST /branches/{key}/rewind`.

```json
{
  "tip_height": 103,
  "tip_block_hash": "0000...0103",
  "tip_context_size": 28,
  "back_to_height": 100,
  "back_to_block_hash": "0000...0100",
  "back_to_context_size": 27,
  "num_of_commits": 3
}
```

| Field              | Type         | Description                                                          |
| ------------------ | ------------ | -------------------------------------------------------------------- |
| tip_height         | integer      | Caller's view of the live tip; must equal the live checkpoint         |
| tip_block_hash     | string       | Caller's view of the live tip hash; 64-char hex                       |
| tip_context_size   | integer      | Logical size of the checkpoint named by the tip fields                |
| back_to_height     | integer\|null | Target height; must be `< tip_height`. **Null (with a null hash) targets `S0`** |
| back_to_block_hash | string\|null  | Target hash; 64-char hex, or null together with `back_to_height` for `S0` |
| back_to_context_size | integer    | Required journal-derived logical size of the target                   |
| num_of_commits     | integer\|null | Optional cross-check; when set must equal `tip_height - back_to_height`, or the full retained depth when targeting `S0` |

Both context-size fields are required. They are fail-closed caller assertions: CTAM derives the
tip and target sizes from pending resize transitions plus the retained journal, compares them
with the request, and returns `409 rewind-history-mismatch` without changing the branch if either
assertion differs.

---

### RewindBranchResponse

```json
{
  "status": "rewound",
  "branch_key": 12,
  "tip_height": 103,
  "tip_block_hash": "0000...0103",
  "back_to_height": 100,
  "back_to_block_hash": "0000...0100",
  "num_of_commits": 3,
  "overlay_entries": 4211,
  "ctx_seed": 1670,
  "context_size": 27,
  "rewind_depth": 5
}
```

| Field              | Type    | Description                                                   |
| ------------------ | ------- | ------------------------------------------------------------- |
| status             | string  | Always `"rewound"` on success                                |
| branch_key         | integer | Rewound branch key                                            |
| tip_height         | integer | Live tip height used as the source                            |
| tip_block_hash     | string  | Live tip hash used as the source                              |
| back_to_height     | integer\|null | Historical checkpoint presented by the branch; null for `S0` |
| back_to_block_hash | string\|null  | Historical checkpoint hash; null for `S0`                    |
| num_of_commits     | integer | Folded journal depth (`tip_height - back_to_height`)           |
| overlay_entries    | integer | Entries in the collapsed symmetric-difference overlay         |
| ctx_seed           | integer | Sliding-window seed at the historical checkpoint              |
| context_size       | integer | Journal-derived logical size at the historical checkpoint     |
| rewind_depth       | integer | Operands retained; unchanged by branch rewind                 |

The returned `context_size` is authoritative for subsequent branch-backed hashing and mining.
It may differ from `/status.context_size` when the branch represents a checkpoint across a resize
boundary.

---

### StateInfoResponse

Persisted-checkpoint summary from `GET /admin/state`. Read from the trunk **header only** — the
bitspace body is never decoded.

```json
{
  "present": true,
  "state_path": "/var/lib/ctam/state.bin",
  "format_version": 6,
  "generation": 12,
  "context_size": 27,
  "trunk_hash": "7d2b8f1c4e6a09b35d8c1f0a2e7b46d9c035a81e6f2d47b90c1a5e836d40f7b2",
  "checkpoint_height": 812345,
  "checkpoint_block_hash": "00000000000000000002...",
  "branch_count": 0,
  "rewind_depth": 16,
  "bytes_on_disk": 16781312,
  "modified_unix": 1753000000,
  "in_sync": true,
  "last_save_error": null
}
```

| Field                 | Type         | Description                                             |
| --------------------- | ------------ | ------------------------------------------------------- |
| present               | boolean      | `false` on first boot; detail fields are then `null`     |
| state_path            | string       | Configured `--state-path`                                |
| format_version        | integer|null | On-disk format; 6 current and **only** loadable — pre-v6 refused, no migration |
| generation            | integer|null | Monotonic counter shared by all three state files        |
| context_size          | integer|null | Persisted context size exponent                          |
| trunk_hash            | string|null  | Persisted trunk identity, 64-char lowercase hex          |
| checkpoint_height     | integer|null | Persisted BNG checkpoint height                          |
| checkpoint_block_hash | string|null  | Persisted BNG checkpoint hash                            |
| branch_count          | integer|null | Branches in the persisted state                          |
| rewind_depth          | integer|null | Rewind operands retained on disk                         |
| bytes_on_disk         | integer      | Total size of the state directory                        |
| modified_unix         | integer|null | Newest mtime across the state files                      |
| in_sync               | boolean      | Whether a restart resumes at the live checkpoint         |
| last_save_error       | string|null  | Sticky reason the last persist failed                    |

---

### SaveStateRequest / SaveStateResponse

```json
{ "fsync": true }
```

| Field | Type    | Description                                                            |
| ----- | ------- | ---------------------------------------------------------------------- |
| fsync | boolean | Optional, default `true`. Durable write-through before rename.          |

```json
{
  "status": "saved",
  "generation": 13,
  "context_size": 27,
  "trunk_hash": "7d2b8f1c4e6a09b35d8c1f0a2e7b46d9c035a81e6f2d47b90c1a5e836d40f7b2",
  "checkpoint_height": 812345,
  "checkpoint_block_hash": "00000000000000000002...",
  "bytes_written": 16781312,
  "fsync": true
}
```

---

### LoadStateRequest / LoadStateResponse

```json
{
  "path": null,
  "expect_height": 812345,
  "expect_block_hash": "00000000000000000002...",
  "force": false
}
```

| Field             | Type         | Description                                                        |
| ----------------- | ------------ | ------------------------------------------------------------------ |
| path              | string|null  | Source dir; `null` reloads `--state-path`. Non-null requires `--state-load-root`. |
| expect_height     | integer|null | Precondition on the checkpoint about to be loaded                  |
| expect_block_hash | string|null  | Precondition; 64-char hex                                          |
| force             | boolean|null | Permit discarding live branches (default `false`)                  |

```json
{
  "status": "loaded",
  "source_path": "/var/lib/ctam/baked",
  "old_context_size": 27,
  "new_context_size": 28,
  "context_size_changed": true,
  "old_height": 812340,
  "new_height": 812345,
  "old_block_hash": "...",
  "new_block_hash": "...",
  "trunk_hash": "7d2b8f1c4e6a09b35d8c1f0a2e7b46d9c035a81e6f2d47b90c1a5e836d40f7b2",
  "branch_count": 0,
  "rewind_depth": 16,
  "generation": 14
}
```

`context_size_changed` is the field to watch: a load adopts the **stored** context size, which
invalidates any in-flight mining work.

---

### ContextSize

Context size query response.

```json
{
  "context_size": 27
}
```

| Field        | Type    | Description                  |
| ------------ | ------- | ---------------------------- |
| context_size | integer | Current context size exponent |

---

### ResizeRequest

Request to resize the context.

```json
{
  "context_size": 28
}
```

| Field        | Type    | Description                                                        |
| ------------ | ------- | ------------------------------------------------------------------ |
| context_size | integer | New context size exponent (>= 27, < `usize::BITS`, typically 64)    |

---

### ContextResize

Response after context resize operation.

```json
{
  "old": 27,
  "new": 28,
  "old_backing_context_size": 27,
  "new_backing_context_size": 28
}
```

| Field | Type    | Description                      |
| ----- | ------- | -------------------------------- |
| old   | integer | Previous context size exponent   |
| new   | integer | New context size exponent        |
| old_backing_context_size | integer | Previous retained backing exponent |
| new_backing_context_size | integer | New retained backing exponent |

---

## Branch DTOs

### BranchInfo

Information about a single branch.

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

| Field           | Type         | Description                                             |
| --------------- | ------------ | ------------------------------------------------------- |
| key             | integer      | Unique branch identifier                                |
| name            | string       | Optional human-readable name (null if not set)          |
| parent_trunk_hash | string     | Trunk identity this branch forked from                  |
| orphan          | boolean      | Explicit persisted orphan lifecycle state               |
| cxor_count      | integer      | Number of CXOR operations performed on this branch      |
| overlay_entries | integer      | Number of sparse trunk-diff entries                     |
| last_ctx_seed   | integer|null | Sliding-window seed for the next operation              |
| rewind          | object|null  | Persisted rewind provenance, or null                    |

---

### BranchList

Response containing a list of branches.

```json
{
  "branches": [
    {
      "key": 1,
      "name": "experiment-1",
      "parent_trunk_hash": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
      "orphan": false,
      "cxor_count": 5
    },
    {
      "key": 2,
      "name": null,
      "parent_trunk_hash": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
      "orphan": false,
      "cxor_count": 0
    }
  ]
}
```

| Field    | Type                   | Description         |
| -------- | ---------------------- | ------------------- |
| branches | array of BranchInfo    | List of all branches |

---

### CreatedBranch

Response after creating or cloning a branch.

```json
{
  "new_branch_key": 3
}
```

| Field            | Type    | Description                          |
| ---------------- | ------- | ------------------------------------ |
| new_branch_key   | integer | Key of the newly created/cloned branch |

---

### CloneBranchRequest

Optional request body for cloning a branch.

```json
{
  "name": "cloned-experiment-1"
}
```

| Field | Type    | Description                      |
| ----- | ------- | -------------------------------- |
| name  | string  | Optional name for cloned branch   |

---

## CXOR DTOs

### CxorRequest

Request to perform CXOR transformation on a branch.

```json
{
  "context_size": 27,
  "stream": ["aabbccdd", "11223344", "ffeeddcc"]
}
```

| Field        | Type              | Description                                      |
| ------------ | ----------------- | ------------------------------------------------ |
| context_size | integer           | Must match machine's current context size        |
| stream       | array of strings  | Hex-encoded blocks to XOR in sequence            |

**Validation:**
- `context_size` must equal machine's current context size
- `stream` items must be valid hex (0-9, a-f, A-F)
- No size limit per block, but reasonable sizes recommended

---

### CxorResponse

Response after CXOR transformation.

```json
{
  "context_size": 27,
  "branch_key": 1,
  "branch_name": "experiment-1",
  "branch_cxor_count": 6,
  "result": "1122334455667788"
}
```

| Field             | Type    | Description                                      |
| ----------------- | ------- | ------------------------------------------------ |
| context_size      | integer | Context size used (echoed from request)          |
| branch_key        | integer | Key of transformed branch                        |
| branch_name       | string  | Name of branch (null if not set)                 |
| branch_cxor_count | integer | Updated CXOR operation count for the branch      |
| result            | string  | Hex-encoded result of CXOR operation             |

---

### CommitBranchRequest

Optional request body for `POST /branches/{key}/commit`.

```json
{
  "bng_height": 7,
  "bng_block_hash": "00000000000000000000000000000000000000000000000000000000000000cc"
}
```

| Field          | Type          | Description                                                  |
| -------------- | ------------- | ------------------------------------------------------------ |
| bng_height     | integer\|null | BNG block height this commit represents                       |
| bng_block_hash | string\|null  | BNG block hash; 64-char hex, lowercased before storage         |

**Validation:** both fields must be present together or both absent. Supplying only one is
rejected with `422`. The whole body may be omitted, which commits without checkpoint metadata —
and that **clears the retained rewind history**.

For an untouched branch carrying rewind provenance, omitting the body selects a pure pop. For a
mutated rewind branch, these fields are required and describe the replacement tip. The replaced
suffix is popped and a replacement operand relative to the rewind base is appended. Omitting
metadata for that reorg is `409 reorg-metadata-required`.

---

### CommitStatus

Response after committing a branch.

```json
{
  "status": "committed"
}
```

| Field  | Type   | Description               |
| ------ | ------ | ------------------------- |
| status | string | Always "committed" on success |

---

## Crypto DTOs

### CtaSha256Request

Request for CTA-SHA256 hashing with optional context injection.

```json
{
  "payload_hex": "48656c6c6f",
  "initial_state_hex": null,
  "context_size_difficulty": 27,
  "injection_rounds_difficulty": 4,
  "clone_from": 1,
  "keep_branch": false,
  "branch_name": "cta_hash_op"
}
```

| Field                              | Type    | Description                                      |
| ---------------------------------- | ------- | ------------------------------------------------ |
| payload_hex                        | string  | Hex-encoded unpadded payload bytes; required     |
| initial_state_hex                  | string  | Custom 32-byte initial state (64 hex chars); optional |
| context_size_difficulty             | integer | Expected selected-branch context size; required  |
| injection_rounds_difficulty         | integer | Injection rounds count (0-64); default 4         |
| clone_from                         | integer | Clone source branch key; optional                |
| keep_branch                        | boolean | Keep branch after hashing; default false         |
| branch_name                        | string  | Name for created/cloned branch; optional         |

**Validation:**
- `payload_hex` must be valid hex; CTAM pads and splits it internally
- `initial_state_hex` must be valid hex, exactly 32 bytes (if provided)
- `context_size_difficulty` must equal `clone_from`'s branch size, or the live machine size when
  `clone_from` is absent
- `injection_rounds_difficulty` integer between 0 and 64
- `clone_from` must be a valid branch key (if provided)

---

### CtaSha256Response

Response after CTA-SHA256 hashing.

```json
{
  "digest_hex": "5f4dcc3b5aa765d61d8327deb882cf99",
  "branch_key": 5,
  "branch_kept": false,
  "injection_rounds_difficulty": 4,
  "rounds": 64
}
```

| Field       | Type    | Description                                      |
| ----------- | ------- | ------------------------------------------------ |
| digest_hex  | string  | SHA-256 digest as hex                            |
| branch_key  | integer | Key of branch used for injection (or created)    |
| branch_kept | boolean | Whether branch was retained after hashing        |
| injection_rounds_difficulty | integer | Number of injection rounds performed (0-64)      |
| rounds      | integer | Number of SHA-256 rounds (always 64)             |

---

## Mining DTOs

### MineCSha256Request

Request body for `POST /mining` and the legacy `POST /crypto/mine_csha256`.

```json
{
  "payload_hex": "00000000000000000000000000000000",
  "nonce_offset": 0,
  "nonce_start": 0,
  "nonce_end": 1000,
  "initial_state_hex": null,
  "energy_difficulty": 545259519,
  "context_size_difficulty": 27,
  "injection_rounds_difficulty": 16,
  "clone_from": null,
  "keep_branch": false,
  "branch_name": null
}
```

| Field                              | Type    | Description                                      |
| ---------------------------------- | ------- | ------------------------------------------------ |
| payload_hex                        | string  | Mining payload bytes before CTAM-owned padding   |
| nonce_offset                       | integer | Byte offset where the 4-byte little-endian nonce is written |
| nonce_start                        | integer | First nonce in the inclusive search range        |
| nonce_end                          | integer | Last nonce in the inclusive search range         |
| initial_state_hex                  | string  | Optional 32-byte initial SHA-256 state           |
| energy_difficulty             | integer | Bitcoin compact target; the digest is compared to it as a little-endian 256-bit integer |
| context_size_difficulty            | integer | Expected selected-branch context size; required  |
| injection_rounds_difficulty        | integer | Effective CTA-SHA256 injection rounds; optional  |
| clone_from                         | integer | Clone source branch key; optional                |
| keep_branch                        | boolean | Keep winning branch when a nonce is found        |
| branch_name                        | string  | Name for created/cloned working branch; optional |

**Validation:**
- `payload_hex` must be valid hex
- `nonce_offset` must allow 4 bytes to be written inside `payload_hex`
- `nonce_start` must be less than or equal to `nonce_end`
- `energy_difficulty` must encode a valid positive 256-bit target
- `context_size_difficulty` must equal `clone_from`'s branch size, or the live machine size when
  `clone_from` is absent

---

### MineCSha256Response

Response from the legacy synchronous `POST /crypto/mine_csha256`. Terminal by construction — the
search has already finished when this is returned.

```json
{
  "found": true,
  "digest_hex": "...4c9e0fbb00000000",
  "branch_key": 7,
  "branch_kept": false,
  "winning_nonce": 42,
  "nonce_start": 0,
  "nonce_end": 1000,
  "nonce_offset": 0,
  "attempts": 43,
  "energy_difficulty": 545259519,
  "context_size_difficulty": 27,
  "injection_rounds_difficulty": 4,
  "rounds": 64
}
```

| Field                       | Type          | Description                                              |
| --------------------------- | ------------- | -------------------------------------------------------- |
| found                       | boolean       | Whether a nonce met the target                            |
| digest_hex                  | string\|null  | Winning digest, or `null` when the range was exhausted. Read little-endian, so the significant end is on the right |
| branch_key                  | integer       | Working branch key used for the search                    |
| branch_kept                 | boolean       | True only when a winner was found *and* `keep_branch`     |
| winning_nonce               | integer\|null | Winning nonce, or `null`                                  |
| nonce_start / nonce_end     | integer       | Echoed inclusive search range                             |
| nonce_offset                | integer       | Echoed byte offset of the nonce                           |
| attempts                    | integer       | Nonces evaluated; equals the range size when not found    |
| energy_difficulty           | integer       | Echoed compact target                                     |
| context_size_difficulty     | integer\|null | Validated major difficulty (always populated on success)  |
| injection_rounds_difficulty | integer       | Effective injection rounds after defaulting and capping   |
| rounds                      | integer       | SHA-256 round count; always 64                            |

---

### MiningJobSummary

Compact job view returned by `GET /mining`.

```json
{
  "job_id": "1",
  "status": "running",
  "nonce_start": 0,
  "nonce_end": 4294967295,
  "attempts": 1048576,
  "found": false
}
```

| Field       | Type    | Description                                      |
| ----------- | ------- | ------------------------------------------------ |
| job_id      | string  | Server-assigned mining job identifier            |
| status      | string  | `running`, `completed`, `stopped`, or `failed`   |
| nonce_start | integer | First nonce in the job range                     |
| nonce_end   | integer | Last nonce in the job range                      |
| attempts    | integer | Number of nonce attempts completed so far        |
| found       | boolean | Whether a winning nonce has been found           |

---

### MiningJobListResponse

Response from `GET /mining`.

```json
{
  "jobs": [
    {
      "job_id": "1",
      "status": "running",
      "nonce_start": 0,
      "nonce_end": 4294967295,
      "attempts": 1048576,
      "found": false
    }
  ]
}
```

| Field | Type                       | Description                  |
| ----- | -------------------------- | ---------------------------- |
| jobs  | array of MiningJobSummary  | Current mining job registry  |

---

### MiningJobResponse

Detailed job view returned by `POST /mining`, `GET /mining/{job_id}`, and `POST /mining/{job_id}/stop`.

```json
{
  "job_id": "1",
  "status": "completed",
  "found": true,
  "digest_hex": "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff",
  "winning_nonce": 42,
  "attempts": 43,
  "nonce_start": 0,
  "nonce_end": 1000,
  "nonce_offset": 0,
  "branch_key": 7,
  "branch_kept": false,
  "energy_difficulty": 545259519,
  "context_size_difficulty": 27,
  "injection_rounds_difficulty": 16,
  "rounds": 64,
  "error": null
}
```

| Field                              | Type    | Description                                      |
| ---------------------------------- | ------- | ------------------------------------------------ |
| job_id                             | string  | Server-assigned mining job identifier            |
| status                             | string  | `running`, `completed`, `stopped`, or `failed`   |
| found                              | boolean | Whether a winning nonce has been found           |
| digest_hex                         | string  | Winning digest, or null. Read little-endian, so the significant end is on the right |
| winning_nonce                      | integer | Winning nonce, or null                           |
| attempts                           | integer | Number of nonce attempts completed               |
| nonce_start                        | integer | First nonce in the job range                     |
| nonce_end                          | integer | Last nonce in the job range                      |
| nonce_offset                       | integer | Byte offset of the nonce in `payload_hex`     |
| branch_key                         | integer | Working branch key used for the search           |
| branch_kept                        | boolean | Whether the winning branch was retained          |
| energy_difficulty             | integer | Compact target; the digest is compared to it as a little-endian 256-bit integer |
| context_size_difficulty            | integer | Effective major CTAM difficulty context size     |
| injection_rounds_difficulty        | integer | Effective injection rounds count                 |
| rounds                             | integer | SHA-256 round count; always 64                   |
| error                              | string  | Failure detail, or null                          |

---

## Error DTO

### ProblemDetails

RFC 7807 problem details error response.

```json
{
  "type": "about:blank",
  "title": "Not Found",
  "status": 404,
  "detail": "Branch not found"
}
```

| Field  | Type    | Description                                      |
| ------ | ------- | ------------------------------------------------ |
| type   | string  | Problem type URI (currently "about:blank")       |
| title  | string  | Human-readable title (e.g., "Not Found")         |
| status | integer | HTTP status code (numeric)                       |
| detail | string  | Detailed error message                           |

**Content-Type:** `application/problem+json`

---

## Trunk identity: the cross-repo encoding

> **BNG-local page.** Upstream `doc/api/` documents `trunk_hash` as an opaque hex string. BNG does
> not treat it as opaque — it **recomputes S0 in C++ and compares** — so the preimage layout is
> reproduced here from the normative source, `ctam/src/state/identity.rs` (CTAM-0008 §2–§3).
> If the two ever disagree, the Rust file wins and this page is stale.

Every value is a **BIP-340 tagged hash**:

```
TaggedHash(tag, msg) = SHA256( SHA256(tag) ‖ SHA256(tag) ‖ msg )
```

The doubled tag prefix is exactly one SHA-256 block, so the midstate can be precomputed.

### S0 — the network identity

```
tag = "BNG/CTAM/TrunkS0/1"
msg = floor_context_size:u64le ‖ resize_seed_blob_sha256:[32] ‖ seed_empty_trunk:u8
```

**All four inputs are per-network constants**, floor context size included: it is the protocol
floor, pinned at 27 (`CTAMDifficultyTriple::MIN_MAJOR_CONTEXT_SIZE`, `machine::DEFAULT_CONTEXT_SIZE`),
and never the live `context_size`. That is what makes the value an identity rather than a
position: BNG derives it from `chainparams` before the connection exists, and a server on another
network cannot produce a matching one whatever it reports about itself. The live `context_size` is
excluded deliberately — it moves with difficulty retargeting, so a handshake built on it would
pass at startup and begin failing at the first retarget between two correctly configured peers.

`seed_empty_trunk` is **not optional padding**: it selects whether a fresh trunk is zeroed or
filled from the seed blob, so two nodes with the same blob and opposite settings of
`always_preseed_random_state` hold materially different initial trunks. Without it they would
compute an identical S0 and the divergence would stay silent.

The server publishes its own value as **`network_s0_hash`** on `GET /status` (0.7.1). Compare
that against the locally derived one; never adopt the server's. See
[`03-admin.md`](03-admin.md#network-identity-handshake) for the three handshake outcomes.

**Changed in 0.7.1.** 0.7.0 evaluated this preimage at the *live* `context_size` and called the
result S0, which made it a function of chain state. The preimage, the tag and the fixed vectors
are unchanged — only which `context_size` goes in, and there is now a field carrying the answer.

### The reset origin — the same preimage at the live size

The same function evaluated at the live `context_size` is what `POST /admin/reset` installs as
`trunk_hash`, and what the chain below links off (`Machine::reset_trunk_hash`). It identifies a
**trunk generation**, not a network.

`trunk_hash ==` that value is an exact **"the trunk is at `S0`"** test. Under the chain rule below
no commit can land on it, and the two ways to be there both *are* `S0`: a reset installs it, and
(since 0.7.2) a rewind that unwinds the whole journal pops back onto it, restoring the recorded
value along with the bits and the seed. This is why there is no `is_initial_state` flag on
`/status`, and why none should be added: a second way to ask one question only invites the two
answers to disagree. BNG resets at 27, where the reset origin and `network_s0_hash` coincide, so
the test reads as `trunk_hash == network_s0_hash` off a single response with nothing recomputed.
Resetting at another size makes them differ; that is a machine-level affordance for CTAM's own
tests, not a BNG path.

### S1+ — one link per commit

```
tag = "BNG/CTAM/TrunkId/1"
msg = prev_trunk_hash:[32]
    ‖ branch_digest:[32]
    ‖ checkpoint_tag:u8 ‖ bng_height:u64le ‖ len(bng_block_hash):u64le ‖ bng_block_hash:ascii
    ‖ context_size:u64le

tag = "BNG/CTAM/BranchDigest/1"
msg = len(states):u64le ‖ { index:u64le ‖ value:u8 } ascending by index
    ‖ branch.context_size:u64le
    ‖ seed_tag:u8 ‖ branch.last_ctx_seed:u64le
    ‖ len(resize_transitions):u64le ‖ { from_context_size:u64le ‖ to_context_size:u64le
      ‖ from_ctx_seed:u64le ‖ overwritten_start:u64le ‖ overwritten_len:u64le
      ‖ len(overwritten_bytes):u64le ‖ overwritten_bytes } …
```

S1+ is **not** independently computable by BNG — the chain covers the branch overlay, which only a
CTAM instance that replayed the same blocks has. What it buys is cross-node agreement (two servers
that replayed the same chain report the same hash), round-trip agreement (rewinding to height *N*
restores the hash observed at *N*), and non-repetition.

Rules that are easy to get wrong:

- **Fixed-width little-endian everywhere. No native `usize`** — 8 bytes on a 64-bit build, 4 on a
  32-bit one.
- **`branch.states` is a `HashMap`; sort ascending by index before hashing.** Overlay keys are
  `Vec<usize>` but CTA addresses the trunk with `context[0]` alone, so that single index is what
  is hashed, as a `u64`.
- **Optional fields carry an explicit presence tag** (`0x00` absent / `0x01` present) followed by
  a zeroed fixed-width value — never `unwrap_or(0)`, never omitted. Field boundaries in the
  concatenated preimage stay fixed. For `last_ctx_seed`, `None` means *inherit the parent's seed*
  and `Some(0)` means *set it to zero*: two different next-block address distributions.
- **An uncheckpointed commit chains too**, with `checkpoint_tag = 0x00`, `bng_height = 0` and an
  empty (length-0) block hash. It moved trunk bits, so it must move the identity — otherwise
  `parent_trunk_hash == trunk_hash` stops detecting the generation change and a worker's branch
  can return live against a trunk it no longer matches.
- **Block hashes are lowercased before hashing**, so the same block reached through
  differently-cased hex cannot yield two identities.
- **The digest covers the delta, not the resulting trunk.** Commit is a GF(2) flip; XOR is
  self-inverse and commutative, so two different histories can leave byte-identical trunks. A
  state hash cannot tell them apart. (It would also cost `2^context_size` bits to compute — 16 MiB
  at `context_size 27`, doubling per bit.)
- `key`, `parent`, `name`, `orphaned`, `cxor_count` and `rewind` are **excluded** from the branch
  digest. They are bookkeeping, and a restarting `key` would make the digest non-reproducible.

Bump the tag version (`/1` → `/2`) if any of this changes.

### Fixed vectors

Pinned in `ctam/src/state/identity.rs::fixed_vectors`. A BNG-side implementation of S0 must
reproduce the first two; the rest are recorded so a future divergence is attributable.

| Value | Inputs | Expected |
|---|---|---|
| S0 | floor `27`, blob digest all-zero, `seed_empty_trunk = false` | `6b0b2e812900329e7d5b3dc7f6549e23df9562584044e46b6210763662f3145c` |
| S0 | floor `27`, blob digest all-zero, `seed_empty_trunk = true` | `4454e501b10b6e7e0d9b342ea6deea4da13bdf708267c8b6e25e672411fe4e7f` |
| **S0, shipped blob** | floor `27`, `b3f09ab7…63e1`, `seed_empty_trunk = false` | `c5a1b4c390b9a2a4ea261c1f77e236fea035c7cb5ac5cd57323891fb84dc0ad9` |
| **S0, shipped blob** | floor `27`, `b3f09ab7…63e1`, `seed_empty_trunk = true` | `d0b3eb3254f24b7f2854fe9c63614f8bf08009f825f48ab7c5462f9f36034ac7` |
| branch_digest | states `{0:true, 5:false, 300:true}`, `context_size 27`, `last_ctx_seed Some(0x1234)`, one resize transition | `287395868b84df163d40e436ff84e7510931cc21fb88ea84b8693c95c5b94517` |
| chain link | that digest over the origin at `(27, zeros, true)`, checkpoint `(42, "ab"×32)`, `context_size 28` | `06946de8124f62acc4a53f29061f3ff1e60b4a5a4573bdd1c0787ffa676cc681` |
| chain link, no checkpoint | same, `checkpoint = None` | `45c76f882f717a41012341c2fcbb061a3e0a3ae7ec52e18ffb356c5331975cf0` |

**Note the flag's effect.** The paired S0 rows differ in one byte of preimage and share no
structure in the output — which is the whole point.

The two **shipped-blob** rows are the real network identities: `b3f09ab7…63e1` is the digest of
the `minrndseed.blob` every BNG network pins, so one of these two values is what a correctly
configured server publishes as `network_s0_hash`. Which one depends on `always_preseed_random_state`
— the harness starts CTAM with **no config file**, where the server's own default is `false`, while
the shipped `config.toml` sets it `true`. A deployment using that config file is therefore not this
network's server, and the handshake says so at startup instead of deriving different block ids in
silence.

---

## Type Specifications

### Integer Types

- **Key fields** (branch_key, etc.): Unsigned 64-bit (u64)
  - Range: 0 to 2^64 - 1
  - JSON representation: decimal number
  - Branch keys **restart**: `create_branch` allocates `max + 1` from a registry that every commit
    clears, so a key is unique only within one trunk generation

- **Identity fields** (trunk_hash, parent_trunk_hash): 64-character lowercase hex string
  - JSON representation: string, never a number
  - A `trunk_hash` **never repeats**, which is what makes `parent_trunk_hash == trunk_hash` a
    sound generation check — see [Trunk identity](#trunk-identity-the-cross-repo-encoding) below

- **Count fields** (branch_count, cxor_count): Unsigned 64-bit (u64)
  - Range: 0 to 2^64 - 1

- **Size fields** (context_size, injection_rounds_difficulty): Unsigned integer
  - Context size: 27 (`DEFAULT_CONTEXT_SIZE`, the protocol floor) to `usize::BITS - 1`
    (63 on 64-bit systems)
  - Injection rounds: 0 to 64. Values above 64 are silently capped rather than rejected
  - Nonce fields (`nonce_start`, `nonce_end`, `winning_nonce`): unsigned 32-bit (u32)

### String Types

- **Hex strings**: Valid hexadecimal (0-9, a-f, A-F)
  - Case-insensitive (a-f or A-F accepted)
  - Even number of characters (each byte = 2 hex chars)
  - Typically represented as lowercase in responses

- **Names**: Optional human-readable strings
  - No enforced format
  - Can be any UTF-8 string
  - Null if not set

- **Version**: Semantic version (e.g., "0.7.0")

### Boolean Types

- **Orphan, branch_kept**: true/false

---

## Common Field Patterns

### Hex Encoding

All binary data is hex-encoded for JSON transport:

```
bytes: [0xAA, 0xBB, 0xCC, 0xDD]
hex:   "aabbccdd"
```

**Example conversions:**
```bash
# Binary to hex
echo -n "Hello" | xxd -p -c 256
# Output: 48656c6c6f

# Hex to binary
echo "48656c6c6f" | xxd -r -p | od -c
# Output: H e l l o
```

### Null Fields

Optional fields may be null in responses:

```json
{
  "key": 1,
  "name": null,
  "parent_trunk_hash": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
}
```

### Empty Arrays

List endpoints return empty arrays if no items:

```json
{
  "branches": []
}
```

---

## Serialization Examples

### Request Body

```json
{
  "context_size": 27,
  "stream": ["deadbeef", "cafebabe"]
}
```

Serialize with:
```bash
curl -X POST http://127.0.0.1:8080/branches/1/cxor \
  -H "Content-Type: application/json" \
  -d '{"context_size": 27, "stream": ["deadbeef", "cafebabe"]}'
```

### Response Body

```json
{
  "context_size": 27,
  "branch_key": 1,
  "branch_name": null,
  "branch_cxor_count": 1,
  "result": "75441811"
}
```

Parse with:
```bash
curl -s http://127.0.0.1:8080/branches/1 | jq '.result'
# Output: "result_hex_string"
```

---

## Notes

- All field names in JSON use snake_case (lowercase with underscores)
- No extra fields are returned (only documented fields)
- Responses are consistent: same field order, same null representations
- Large integers (u64) are safe in JSON; no precision loss

## Related

- [Admin Endpoints](03-admin.md) — Admin DTOs in context
- [Branch Endpoints](04-branches.md) — Branch DTOs in context
- [Crypto Endpoints](06-crypto.md) — Crypto DTOs in context
- [Mining Endpoints](07-mining.md) — Mining DTOs in context
