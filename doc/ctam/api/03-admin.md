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
  "ctam_version": "0.7.2",
  "status": "running",
  "context_size": 27,
  "backing_context_size": 28,
  "required_backing_context_size": 28,
  "trunk_hash": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
  "network_s0_hash": "d0b3eb3254f24b7f2854fe9c63614f8bf08009f825f48ab7c5462f9f36034ac7",
  "bng_height": null,
  "bng_block_hash": null,
  "branch_count": 5,
  "rewind_depth": 3,
  "rewind_usable_depth": 2,
  "rewind_oldest_height": 812343,
  "rewind_oldest_block_hash": "00000000000000000000abc...",
  "rewind_oldest_context_size": 27,
  "rewind_can_reach_s0": false,
  "pending_context_resizes": 1,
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

### Response Fields

- **ctam_version** (string) — CTAM version, from `CARGO_PKG_VERSION` (e.g., "0.7.2")
- **status** (string) — Machine status; always `"running"` if responsive
- **context_size** (integer) — Current context size (exponent); context bitspace = 2^context_size
- **backing_context_size** (integer) — Physical trunk allocation exponent currently retained
- **required_backing_context_size** (integer) — Reachability high-water mark from the live
  trunk, journal, and live branches; explains why backing has not yet shrunk
- **trunk_hash** (string) — Trunk identity, 64-char lowercase hex. **Moves with the chain**: it is
  set to a reset origin value by `POST /admin/reset` and chained by every commit. On a freshly
  reset machine it equals `network_s0_hash`. Do not use it to identify the network — that is
  `network_s0_hash`
- **network_s0_hash** (string) — **Network identity (`S0`)**, 64-char lowercase hex. A per-network
  constant: invariant across resize, commit, reset and restart. This is the handshake value; see
  [Network identity handshake](#network-identity-handshake) below
- **bng_height** (integer|null) — BNG block height represented by the current trunk checkpoint
- **bng_block_hash** (string|null) — BNG block hash represented by the current trunk checkpoint
- **branch_count** (integer) — Number of active branches
- **rewind_depth** (integer) — Rewind operands retained **in memory**. `GET /admin/state`
  reports the same count *as persisted*; the two disagreeing is what `state_in_sync: false`
  means, so the two are deliberately not merged
- **rewind_usable_depth** (integer) — how many of those a rewind would actually accept across
  recorded context-size transitions. The walk stops at a corrupt/disconnected operand.
  **Plan jumps against this, not `rewind_depth`.**
- **rewind_oldest_height** (integer|null) — checkpoint a full-depth rewind would land on;
  `null` when the runway is zero **and** when the landing state is `S0`, which is a state rather
  than a block and so has no height — `rewind_can_reach_s0` is what distinguishes the two
- **rewind_oldest_block_hash** (string|null) — its hash
- **rewind_oldest_context_size** (integer|null) — its journal-derived logical size
- **rewind_can_reach_s0** (boolean) — `true` when rewinding the full `rewind_usable_depth` would
  land on `S0`, the reset state that precedes the first committed block. Address that target with
  **null** `back_to_height` and `back_to_block_hash` on `POST /branches/{key}/rewind`.
  It describes where the runway *ends*, not where the machine is: once you actually arrive at
  `S0` the journal has been consumed, so `bng_height` is null, `rewind_usable_depth` is `0`, and
  this is `false`. It is also `false` once `rewind_history_depth` has evicted the genesis-side
  operand, and a request for `S0` then answers `409`
- **pending_context_resizes** (integer) — persisted resizes awaiting a checkpointed commit
- **min_context_size** (integer) — Protocol floor for accepted resize requests
- **resize_mode** (string) — Resize execution mode; currently always `"synchronous-blocking"`
- **seed_empty_trunk** (boolean) — whether a fresh trunk is seeded from the blob rather than
  zeroed (`always_preseed_random_state` in `config.toml`). One of the four inputs to
  `network_s0_hash`: two nodes with the same blob and opposite flags hold materially different
  initial trunks, and without this input they would compute the same network identity
- **resize_seed_blob_sha256** (string) — SHA256 digest of the configured `minrndseed.blob`.
  Also an input to `network_s0_hash`
- **resize_seed_blob_size_bytes** (integer) — Size of the configured resize seed blob in bytes;
  the blob is pinned at exactly `2^27 / 8 = 16777216` bytes and its digest is verified on load
- **persisted_height** (integer|null) — Checkpoint height a restart would come back at
- **persisted_block_hash** (string|null) — Checkpoint hash a restart would come back at
- **state_in_sync** (boolean) — `false` when the live trunk is ahead of disk, i.e. a persist
  failed. See [`GET /admin/state`](#get-adminstate) for the reason.

### Network identity handshake

`network_s0_hash` identifies the **network**, not the position in it. It is a constant for a
given network, shared by every client and every CTAM server on that network, and it does not
change for anything the chain does — resize, commit, reset or restart.

    S0 = SHA256(SHA256(tag) ‖ SHA256(tag) ‖ floor_context_size:u64le ‖ blob_sha256[32] ‖ seed_empty_trunk:u8)

Four inputs, all per-network constants:

| Input | Value |
|---|---|
| domain tag | `BNG/CTAM/TrunkS0/1` |
| floor context size | the protocol floor, pinned at 27 — **not** the live `context_size` |
| seed blob digest | `resize_seed_blob_sha256` |
| seeding flag | `seed_empty_trunk` |

The live `context_size` is deliberately excluded. It moves with difficulty retargeting, and a
value that follows chain state cannot identify a network: the handshake would start failing the
moment the first retarget landed.

**How a client uses it.** Derive `S0` from your own configuration, once, at startup — before the
connection exists — then read the server's from `GET /status` and compare. Never adopt the value
the server reports; the point is that both sides computed it independently.

Three outcomes, and *no answer is not a wrong answer*:

- **Match** — proceed. The check is not repeated; `S0` cannot change while either process runs.
- **No connection** — nothing has been compared, so nothing is known to be wrong. The server may
  simply not be up yet, which is an ordinary condition rather than a misconfiguration. **Retry**,
  and on giving up report "no CTAM server at `<endpoint>`" — never an identity error.
- **Mismatch** — **refuse to start.** No retry, no fallback, no negotiation: the answer will not
  change, because the two are configured for different networks. Report both hex values and the
  four inputs, since the operator's next step is to fix a config file.

A server that answers but omits `network_s0_hash` is a pre-handshake server. That is an answer,
and it is the wrong one — treat it as a mismatch, not as a missing connection.

To identify the *position* instead, use `trunk_hash`, plus `bng_height` / `bng_block_hash`.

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
  "new": 28,
  "old_backing_context_size": 27,
  "new_backing_context_size": 28
}
```

### Response Fields

- **old** (integer) — Previous context size exponent
- **new** (integer) — New context size exponent
- **old_backing_context_size** / **new_backing_context_size** (integer) — Physical retained
  backing before and after the resize

### Behavior

- **Immediate effect:** New branches and trunk-derived operations use the new context size;
  existing branches keep their own size
- **Prepared checkpoint:** Resize changes the live/prepared view but leaves `bng_height` and
  `bng_block_hash` naming the parent checkpoint. `pending_context_resizes` increases until the
  next checkpointed commit consumes the transition
- **Commit requirement:** While resize transitions are pending, the next ordinary branch commit
  must include both `bng_height` and `bng_block_hash`. An uncheckpointed commit is rejected
  because it could not attach the transition to height/hash-addressable history
- **Existing branches:** Branches own their logical `context_size`. Growth and shrink preserve
  their overlay and seed; a branch larger than the live trunk keeps reading its inactive suffix
  from retained backing. It can be released with `DELETE /branches/{key}`
- **Rewind runway:** Resize preserves the retained journal. `rewind_depth` therefore does not
  normally decrease. Entries requiring backing beyond `max_backing_drift_bits` are evicted
  explicitly, shortening the advertised runway instead of risking an unbounded allocation.
  Pending transitions are attached to the next checkpointed commit, and mixed-size entries
  remain one continuous rewind runway
- **Grow behavior:** Newly exposed state bits are filled by repeated copies of the configured 16 MiB `minrndseed.blob`; CTAM copies full slices and truncates only the final partial copy if needed
- **Shrink behavior:** Shrink changes the logical limit but does not itself truncate reachable
  backing. Reclamation follows journal eviction, branch deletion, commit cleanup, and reset
- **Mining interlock:** Rejected with `409` while a mining job is running. A running worker holds
  its base branch outside the branch map, so resize cannot safely rebase/preserve that in-flight
  view
- **Validation:** Requests below the protocol floor or above the machine limit are rejected with `422`
- **Blocking behavior:** Resize and any reclamation run synchronously and block other operations
  until the new state is persisted

After a successful `27 → 28` resize, `/status` therefore resembles:

```json
{
  "context_size": 28,
  "bng_height": 103,
  "bng_block_hash": "0000...0103",
  "pending_context_resizes": 1
}
```

Committing block 104 with checkpoint metadata moves that transition into block 104's journal
entry and returns `pending_context_resizes` to `0`. A restart preserves either state: an
unconsumed pending transition or the completed mixed-size journal entry.

### Error Cases

| Status | Scenario                                          |
| ------ | ------------------------------------------------- |
| 409    | A mining job is running                           |
| 422    | Context size < 27 or >= `usize::BITS`            |
| 503    | Resize state allocation or persistence fails      |

If validation fails, the response body will contain error details:

```json
{
  "type": "about:blank",
  "title": "Unprocessable Entity",
  "status": 422,
  "code": "invalid-request",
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
operation by default: it does not write a new checkpoint, so a restart still comes back at
whatever is on disk. Pass `persist: true` to write it through. See
[restart reconciliation](../orchestration/OUC-003-restart-reconciliation/README.md) for the
client-side recovery semantics.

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
  "bng_block_hash": null,
  "persist": false
}
```

### Request Fields

- **context_size** (integer, required) — target live context size after reset
  - Must be >= 27 (the protocol floor) and < `usize::BITS`
- **bng_height** (integer|null) — must be `null`
- **bng_block_hash** (string|null) — must be `null`
- **persist** (boolean, optional) — write the reset through to disk. Default `false`

The BNG fields exist for a future state-history restore flow. Sending a non-null value for
either one is rejected today: a freshly seeded trunk labelled with a nonzero height would be a
lie, since the bitspace does not correspond to that block. To reach a warm trunk at a known
checkpoint, use [`POST /admin/state/load`](#post-adminstateload) instead.

### Response

**Status:** 200 OK

```json
{
  "status": "reset",
  "context_size": 27,
  "trunk_hash": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
  "bng_height": null,
  "bng_block_hash": null,
  "branch_count": 0,
  "persisted": false,
  "state_in_sync": false
}
```

- **persisted** (boolean) — whether this reset was written through to disk
- **state_in_sync** (boolean) — `false` when the persisted checkpoint still holds the pre-reset
  trunk. That is the *expected* result of a default reset, not an error

### Behavior

Reset reinitializes the trunk at the requested size and clears branches, BNG checkpoint
metadata, the retained rewind stack, and the mining job registry. It can both grow and shrink the
live state relative to the current size. `trunk_hash` goes back to the **reset origin** for the
requested `context_size` — the same preimage as the network identity, evaluated at that size — so
`trunk_hash == ` that value is an exact "no commits since reset" test with no extra flag on
`/status`.

**BNG resets at 27**, where the reset origin *is* `network_s0_hash`, so `trunk_hash ==
network_s0_hash` reads directly off one response. Resetting at another size is a machine-level
affordance for CTAM's own tests; no BNG path takes it.

A reset does **not** change `network_s0_hash`; nothing does. If you are checking which network a
server belongs to, that is the field, and a reset is irrelevant to it.

**Persistence is opt-in on purpose.** Overwriting the checkpoint on every reset would make a
mistaken reset unrecoverable; leaving it means a restart or `POST /admin/state/load` still
reaches the pre-reset trunk, and `state_in_sync: false` says so immediately.

Set `persist: true` when the reset is the first step of a reset-and-replay: without it, a crash
part-way through the replay brings the daemon back on the very trunk the reset meant to discard.
`POST /admin/state/save` is the equivalent second call.

### Error Cases

| Status | Scenario                                                            |
| ------ | ------------------------------------------------------------------- |
| 422    | `context_size` below 27 or >= `usize::BITS`                          |
| 422    | `bng_height` or `bng_block_hash` is non-null                         |
| 503    | Trunk reinitialization failed (e.g. the resize seed blob is unusable)|
| 503    | `persist: true` and the checkpoint write failed                      |

A `503` from the persist step leaves the machine reset in memory; the reset itself is not rolled
back. Retry with `POST /admin/state/save`.

### Example

```bash
curl -X POST http://127.0.0.1:8080/admin/reset \
  -H "Content-Type: application/json" \
  -d '{"context_size": 27, "bng_height": null, "bng_block_hash": null}'

# Reset as the first step of a replay — durable, so a crash mid-replay does not
# resurrect the discarded trunk.
curl -X POST http://127.0.0.1:8080/admin/reset \
  -H "Content-Type: application/json" \
  -d '{"context_size": 27, "bng_height": null, "bng_block_hash": null, "persist": true}'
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

### Response Fields

- **present** (boolean) — `false` on first boot; every detail field is then `null`
- **format_version** (integer|null) — on-disk format; 6 is current, and it is the **only** version
  that loads. CTAM 0.7.0 deleted the v1–v5 read paths, so a pre-v6 directory is refused outright
  rather than migrated (CTAM-0008 §5): a `trunk_key: u64` sits where 32 bytes of `trunk_hash` now
  go, and mapping the legacy `trunk_key == 0` onto "initial state" would have reproduced the exact
  ambiguity the release removes. Upgrading means stop the CTAM server, discard the state
  directory, replay.
- **generation** (integer|null) — monotonic checkpoint counter shared by all three state files
- **checkpoint_height / checkpoint_block_hash** — the persisted BNG checkpoint
- **rewind_depth** (integer|null) — rewind operands retained **on disk**. Use it to diagnose
  persisted recovery state; plan a live jump against `/status.rewind_usable_depth`.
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
  "trunk_hash": "7d2b8f1c4e6a09b35d8c1f0a2e7b46d9c035a81e6f2d47b90c1a5e836d40f7b2",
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
  "trunk_hash": "7d2b8f1c4e6a09b35d8c1f0a2e7b46d9c035a81e6f2d47b90c1a5e836d40f7b2",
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
  "ctam_version": "0.7.2",
  "status": "running",
  "context_size": 27,
  "trunk_hash": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
  "network_s0_hash": "d0b3eb3254f24b7f2854fe9c63614f8bf08009f825f48ab7c5462f9f36034ac7",
  "bng_height": null,
  "bng_block_hash": null,
  "branch_count": 2,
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
- [Restart reconciliation](../orchestration/OUC-003-restart-reconciliation/README.md) — Reset and recovery orchestration
- [State algebra](../state-algebra.md) — Non-destructive historical branches and rewind-aware commit
- [Context resize](../orchestration/OUC-005-context-resize-and-stale-work/README.md) — Grow/shrink and mixed-size history orchestration
