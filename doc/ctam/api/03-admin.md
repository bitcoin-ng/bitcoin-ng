# Admin Endpoints

Admin endpoints provide system-level operations: health checks, status queries, context size
management, trunk reset, and persisted-state inspection.

| Endpoint                     | Method     | Purpose                                     |
| ---------------------------- | ---------- | ------------------------------------------- |
| `/health`                    | GET        | Liveness probe                              |
| `/status`                    | GET        | Full machine status                         |
| `/admin/context-size`        | GET / POST | Read / resize the context exponent          |
| `/admin/reset`               | POST       | Reinitialize live state at a context size   |
| `/admin/state`               | GET        | Inspect the persisted checkpoint            |
| `/admin/state/save`          | POST       | Force a checkpoint                          |
| `/admin/state/load`          | POST       | Load a checkpoint into the running daemon   |

## GET /health

Health check endpoint. Returns minimal status information.

### Request

```
GET /health
```

### Response

**Status:** 200 OK

```json
{
  "test": "ok",
  "context_size": 27
}
```

### Response Fields

- **test** (string) — Always `"ok"` if server is running
- **context_size** (integer) — Current context size (exponent)

### Use Cases

- Verify server is online and responsive
- Quick check of current context size
- Liveness probe for load balancers

### Example

```bash
curl http://127.0.0.1:8080/health
```

---

## GET /status

Detailed machine status endpoint. Returns comprehensive information about the CTAM machine state.

### Request

```
GET /status
```

### Response

**Status:** 200 OK

```json
{
  "ctam_version": "0.4.0",
  "status": "running",
  "context_size": 27,
  "trunk_key": 0,
  "bng_height": null,
  "bng_block_hash": null,
  "branch_count": 5,
  "min_context_size": 27,
  "resize_mode": "synchronous-blocking",
  "resize_seed_blob_sha256": "b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1",
  "resize_seed_blob_size_bytes": 16777216,
  "persisted_height": null,
  "persisted_block_hash": null,
  "state_in_sync": true
}
```

### Response Fields

- **ctam_version** (string) — CTAM version, from `CARGO_PKG_VERSION` (e.g., "0.4.0")
- **status** (string) — Machine status; always `"running"` if responsive
- **context_size** (integer) — Current context size (exponent); context bitspace = 2^context_size
- **trunk_key** (integer) — Unique identifier for the trunk (typically 0)
- **bng_height** (integer|null) — BNG block height represented by the current trunk checkpoint
- **bng_block_hash** (string|null) — BNG block hash represented by the current trunk checkpoint
- **branch_count** (integer) — Number of active branches
- **min_context_size** (integer) — Protocol floor for accepted resize requests
- **resize_mode** (string) — Resize execution mode; currently always `"synchronous-blocking"`
- **resize_seed_blob_sha256** (string) — SHA256 digest of the configured `minrndseed.blob`
- **resize_seed_blob_size_bytes** (integer) — Size of the configured resize seed blob in bytes;
  the blob is pinned at exactly `2^27 / 8 = 16777216` bytes and its digest is verified on load
- **persisted_height** (integer|null) — Checkpoint height a restart would come back at
- **persisted_block_hash** (string|null) — Checkpoint hash a restart would come back at
- **state_in_sync** (boolean) — `false` when the live trunk is ahead of disk, i.e. a persist
  failed. See [`GET /admin/state`](#get-adminstate) for the reason.

### Use Cases

- Get detailed machine state
- Monitor branch count
- Verify context size matches expectations
- Check version before making version-specific requests

### Example

```bash
curl http://127.0.0.1:8080/status
```

---

## GET /admin/context-size

Retrieve the current context size.

### Request

```
GET /admin/context-size
```

### Response

**Status:** 200 OK

```json
{
  "context_size": 27
}
```

### Response Fields

- **context_size** (integer) — Current context size exponent

### Example

```bash
curl http://127.0.0.1:8080/admin/context-size
```

---

## POST /admin/context-size

Resize the context. This operation affects all branches and the trunk.

### Request

```
POST /admin/context-size
Content-Type: application/json
```

**Body:**
```json
{
  "context_size": 28
}
```

### Request Fields

- **context_size** (integer, required) — New context size exponent
  - Must be >= 27 (`DEFAULT_CONTEXT_SIZE`, the protocol floor)
  - Must be < `usize::BITS` (typically 64 on 64-bit systems)
  - Passing the current size is a no-op that still returns 200

### Response

**Status:** 200 OK

```json
{
  "old": 27,
  "new": 28
}
```

### Response Fields

- **old** (integer) — Previous context size exponent
- **new** (integer) — New context size exponent

### Behavior

- **Immediate effect:** All new branches and operations use the new context size
- **Existing branches:** Existing branch overlays are pruned to the resized address space; entries outside the new range are dropped
- **Grow behavior:** Newly exposed state bits are filled by repeated copies of the configured 16 MiB `minrndseed.blob`; CTAM copies full slices and truncates only the final partial copy if needed
- **Validation:** Requests below the protocol floor or above the machine limit are rejected with `422`
- **Blocking behavior:** Resize runs synchronously and blocks other operations until the new state is persisted

### Error Cases

| Status | Scenario                                          |
| ------ | ------------------------------------------------- |
| 422    | Context size < 27 or >= `usize::BITS`            |
| 503    | Resize state allocation or persistence fails      |

If validation fails, the response body will contain error details:

```json
{
  "type": "about:blank",
  "title": "Unprocessable Entity",
  "status": 422,
  "detail": "context_size too large: got 99, must be < 64"
}
```

### Use Cases

- Adjust context bitspace size for different workloads
- Scale up for larger state spaces
- Scale down for performance (if supported)

### Example

Resize to exponent 29:

```bash
curl -X POST http://127.0.0.1:8080/admin/context-size \
  -H "Content-Type: application/json" \
  -d '{"context_size": 29}'
```

Response:
```json
{
  "old": 27,
  "new": 29
}
```

---

## POST /admin/reset

Reinitialize live machine state at the requested context size. Reset is an **in-memory**
operation: it does not write a new checkpoint, so a restart still comes back at whatever is
on disk. Reset plus ordered replay is the recovery fallback described in
[OUC-003](../orchestration/OUC-003-restart-reconciliation/README.md).

### Request

```
POST /admin/reset
Content-Type: application/json
```

**Body (required):**
```json
{
  "context_size": 27,
  "bng_height": null,
  "bng_block_hash": null
}
```

### Request Fields

- **context_size** (integer, required) — target live context size after reset
  - Must be >= 27 (the protocol floor) and < `usize::BITS`
- **bng_height** (integer|null) — must be `null`
- **bng_block_hash** (string|null) — must be `null`

The BNG fields exist for a future state-history restore flow. Sending a non-null value for
either one is rejected today.

### Response

**Status:** 200 OK

```json
{
  "status": "reset",
  "context_size": 27,
  "trunk_key": 0,
  "bng_height": null,
  "bng_block_hash": null,
  "branch_count": 0
}
```

### Behavior

Reset reinitializes the trunk at the requested size and clears branches, `trunk_key`
(back to `0`), BNG checkpoint metadata, the retained rewind stack, and the mining job
registry. It can both grow and shrink the live state relative to the current size.

### Error Cases

| Status | Scenario                                                            |
| ------ | ------------------------------------------------------------------- |
| 422    | `context_size` below 27 or >= `usize::BITS`                          |
| 422    | `bng_height` or `bng_block_hash` is non-null                         |
| 503    | Trunk reinitialization failed (e.g. the resize seed blob is unusable)|

### Example

```bash
curl -X POST http://127.0.0.1:8080/admin/reset \
  -H "Content-Type: application/json" \
  -d '{"context_size": 27, "bng_height": null, "bng_block_hash": null}'
```

---

## GET /admin/state

Summarize the persisted checkpoint **without loading it**. Reads only the trunk header — never
the bitspace body — so it is cheap enough to poll.

This is the call an orchestrator (BNG) makes to decide rewind vs. reset vs. already-aligned
*before* paying for any replay.

### Request

```
GET /admin/state
```

### Response

**Status:** 200 OK

```json
{
  "present": true,
  "state_path": "/var/lib/ctam/state.bin",
  "format_version": 4,
  "generation": 12,
  "context_size": 27,
  "trunk_key": 8123456789,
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

### Response Fields

- **present** (boolean) — `false` on first boot; every detail field is then `null`
- **format_version** (integer|null) — on-disk format; 4 is current, 0–3 are legacy and still load
- **generation** (integer|null) — monotonic checkpoint counter shared by all three state files
- **checkpoint_height / checkpoint_block_hash** — the persisted BNG checkpoint
- **rewind_depth** (integer|null) — rewind operands retained **on disk**. Compare against the
  gap you intend to undo: a deeper jump will be rejected, so reset+replay is the right choice
  without attempting a rewind first.
- **in_sync** (boolean) — whether a restart would come back at the live in-memory checkpoint
- **last_save_error** (string|null) — sticky reason the last persist failed

### Errors

- **422 Unprocessable Entity** — the state directory exists but cannot be parsed (corrupt,
  truncated, or torn across generations)

---

## POST /admin/state/save

Force a checkpoint. Unlike the commit path — which cannot reject a commit BNG has already
accepted — an I/O failure here is returned to the caller.

Idempotent: calling it when already in sync simply writes a new generation.

### Request

```json
{ "fsync": true }
```

- **fsync** (boolean, optional, default `true`) — request durable write-through before the
  checkpoint is renamed into place. The promise is that the syscall returned success, **not**
  that the data reached stable media.

The body may be omitted entirely.

### Response

**Status:** 200 OK

```json
{
  "status": "saved",
  "generation": 13,
  "context_size": 27,
  "trunk_key": 8123456789,
  "checkpoint_height": 812345,
  "checkpoint_block_hash": "00000000000000000002...",
  "bytes_written": 16781312,
  "fsync": true
}
```

### Errors

- **503 Service Unavailable** — the checkpoint could not be written

---

## POST /admin/state/load

Load a persisted checkpoint into the **running** daemon, without a restart. Backs a hot
state-directory swap and assumeutxo-style "jump to a pre-baked trunk".

**Fails closed.** The source is fully decoded and validated before any live field is touched, so
every error below leaves the running machine exactly as it was.

### Request

```json
{
  "path": null,
  "expect_height": 812345,
  "expect_block_hash": "00000000000000000002...",
  "force": false
}
```

- **path** (string|null) — source directory. Omit to reload the configured `--state-path`.
  A non-null path is honored **only** if it resolves (after canonicalization, so traversal and
  symlinks cannot escape) under the `--state-load-root` launch flag, which is unset by default.
- **expect_height / expect_block_hash** (optional) — preconditions checked against the
  candidate checkpoint before the swap.
- **force** (boolean, default `false`) — permit discarding live branches.

### Response

**Status:** 200 OK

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
  "trunk_key": 8123456789,
  "branch_count": 0,
  "rewind_depth": 16,
  "generation": 14
}
```

A load adopts the **stored** context size — the same "state continuity" rule as startup. When
that differs from the live one, `context_size_changed` is `true` and any in-flight mining work
is invalidated.

The loaded state is written through to the configured `--state-path`, so a subsequent restart
reproduces what is now live.

### Errors

- **403 Forbidden** — `path` is outside `--state-load-root`, or no root is configured
- **404 Not Found** — no persisted state at the requested path
- **409 Conflict** — a precondition did not match, a mining job is running, or live branches
  would be discarded without `force`
- **422 Unprocessable Entity** — the source state is corrupt, truncated, or torn

---

## Common Workflows

### 1. Verify Server is Ready

```bash
curl http://127.0.0.1:8080/health && echo "Server is healthy"
```

### 2. Get Full Status Before Starting Work

```bash
curl http://127.0.0.1:8080/status | jq .
```

Output:
```json
{
  "ctam_version": "0.4.0",
  "status": "running",
  "context_size": 27,
  "trunk_key": 0,
  "bng_height": null,
  "bng_block_hash": null,
  "branch_count": 2,
  "min_context_size": 27,
  "resize_mode": "synchronous-blocking",
  "resize_seed_blob_sha256": "b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1",
  "resize_seed_blob_size_bytes": 16777216,
  "persisted_height": null,
  "persisted_block_hash": null,
  "state_in_sync": true
}
```

### 3. Resize Context Dynamically

```bash
# Get current size
CURRENT=$(curl -s http://127.0.0.1:8080/admin/context-size | jq .context_size)
echo "Current context size: $CURRENT"

# Resize to 28 (must stay >= the protocol floor of 27)
curl -X POST http://127.0.0.1:8080/admin/context-size \
  -H "Content-Type: application/json" \
  -d '{"context_size": 28}'
```

### 4. Monitor Branch Count

```bash
while true; do
  curl -s http://127.0.0.1:8080/status | jq '.branch_count'
  sleep 5
done
```

---

## Notes

- Admin endpoints do not require authentication (currently)
- Resize and branch commit persist a new checkpoint; `POST /admin/reset` deliberately does not
- Resizing context may be computationally expensive for large new sizes
- All operations are synchronous; expect latency proportional to context size
- Resize, reset, commit, and state load all take the machine write lock, so they serialize
  against every other request

## Related

- [Branches](04-branches.md) — Creating and managing branches
- [Data Models](08-data-models.md) — Complete DTO schemas
- [OUC-003](../orchestration/OUC-003-restart-reconciliation/README.md) — Reset plus replay as the recovery fallback
- [State algebra](../state-algebra.md) — Why branch rewind and pop-mode commit are sound
- [OUC-005](../orchestration/OUC-005-context-resize-and-stale-work/README.md) — Orchestrating `POST /admin/context-size` at an epoch boundary
