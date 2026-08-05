# Authentication & Error Handling

## Authentication

### Current Status

**No authentication is currently required.** All endpoints are publicly accessible.

### Future Plans

- API key support (via `Authorization` header)
- Mutual TLS (mTLS) for server-to-server communication
- See proposals in `doc/proposals/` for planned security work

## HTTP Status Codes

The API uses standard HTTP status codes:

| Code | Meaning               | Usage                                                                  |
| ---- | --------------------- | ---------------------------------------------------------------------- |
| 200  | OK                    | Every successful request, including resource creation                   |
| 403  | Forbidden             | `POST /admin/state/load` path outside `--state-load-root`               |
| 404  | Not Found             | Unknown branch, mining job, state path, or unavailable rewind history   |
| 409  | Conflict              | Commit failure, precondition mismatch, mining job already running       |
| 422  | Unprocessable Entity  | Validation error (bad hex, context-size mismatch, corrupt source state) |
| 503  | Service Unavailable   | Resize, reset, or checkpoint write failed                               |

CTAM never returns `201`: creation endpoints such as `POST /branches` respond `200 OK`.

The framework itself can also produce responses that are **not** RFC 7807 problem documents:

| Code | Source                                                        |
| ---- | ------------------------------------------------------------- |
| 400  | Malformed JSON syntax, or an unparsable `{key}` path segment   |
| 404  | Unrouted path (including doc routes when docs are disabled)    |
| 405  | Wrong method for an existing route                             |
| 415  | Missing or wrong `Content-Type` on a body-carrying request     |
| 422  | Well-formed JSON that does not match the request schema        |

## Error Response Format

All application errors are returned in **RFC 7807 Problem Details** format with a stable
machine-readable `code`:

```json
{
  "type": "about:blank",
  "title": "Not Found",
  "status": 404,
  "code": "branch-not-found",
  "detail": "Branch not found"
}
```

### Error Fields

- **type** — Problem type URI (currently `about:blank`)
- **title** — Human-readable title (e.g., "Not Found")
- **status** — HTTP status code (numeric)
- **code** — Stable kebab-case discriminator. Branch on this; `detail` is prose.
- **detail** — Detailed error message

Important orchestration codes include `branch-not-found`, `branch-orphaned`,
`reorg-metadata-required`, `rewind-provenance-invalid`, `rewind-history-unavailable`,
`rewind-history-mismatch`, `tip-mismatch`, `context-size-mismatch`, and
`mining-job-running`.

### Content-Type

Error responses include:

```
Content-Type: application/problem+json
```

## Common Error Scenarios

### 404: Branch Not Found

**Request:**
```bash
curl http://127.0.0.1:8080/branches/999
```

**Response:**
```json
{
  "type": "about:blank",
  "title": "Not Found",
  "status": 404,
  "code": "branch-not-found",
  "detail": "Branch not found"
}
```

**Cause:** The specified branch key does not exist.

**Fix:** Verify the branch key or list branches via `GET /branches`.

---

### 422: Invalid Context Size

**Request:**
```bash
curl -X POST http://127.0.0.1:8080/branches/1/cxor \
  -H "Content-Type: application/json" \
  -d '{
    "context_size": 99,
    "stream": ["aabbccdd"]
  }'
```

**Response:**
```json
{
  "type": "about:blank",
  "title": "Unprocessable Entity",
  "status": 422,
  "code": "context-size-mismatch",
  "detail": "context_size mismatch: got 99, expected 16"
}
```

**Cause:** The provided `context_size` does not match the machine's current context size.

**Fix:** Query `GET /status` to get the correct context size, then retry.

---

### 409: Conflict (Commit Failure)

**Request:**
```bash
curl -X POST http://127.0.0.1:8080/branches/2/commit
```

**Response:**
```json
{
  "type": "about:blank",
  "title": "Conflict",
  "status": 409,
  "code": "branch-orphaned",
  "detail": "Branch is orphaned; cannot commit"
}
```

**Cause:** The branch carries explicit orphan lifecycle state, or it does not exist. The commit
endpoint reports a missing branch as `409`, not `404`; use `code` to distinguish them.

**Fix:** Verify the branch exists and is not orphaned; see
[Branch Operations](05-branch-operations.md#post-brancheskeycommit).

---

### 422: Invalid Hex in CXOR Stream

**Request:**
```bash
curl -X POST http://127.0.0.1:8080/branches/1/cxor \
  -H "Content-Type: application/json" \
  -d '{
    "context_size": 27,
    "stream": ["not_hex_!@#$"]
  }'
```

**Response:**
```json
{
  "type": "about:blank",
  "title": "Unprocessable Entity",
  "status": 422,
  "detail": "invalid hex in stream: ..."
}
```

**Cause:** A hex string in the CXOR stream is malformed.

**Fix:** Ensure all hex strings are valid (0-9, a-f, A-F only).

---

### 422: Invalid Payload Hex

**Request:**
```bash
curl -X POST http://127.0.0.1:8080/crypto/cta_sha256 \
  -H "Content-Type: application/json" \
  -d '{
    "payload_hex": "not-hex"
  }'
```

**Response:**
```json
{
  "type": "about:blank",
  "title": "Unprocessable Entity",
  "status": 422,
  "detail": "invalid hex"
}
```

**Cause:** `payload_hex` is malformed.

**Fix:** Send an even-length hexadecimal string. CTAM accepts arbitrary decoded payload length and applies SHA-style padding internally.

---

### 422: Missing or Stale `context_size_difficulty`

**Request:**
```bash
curl -X POST http://127.0.0.1:8080/crypto/cta_sha256 \
  -H "Content-Type: application/json" \
  -d '{"payload_hex": "48656c6c6f"}'
```

**Response:**
```json
{
  "type": "about:blank",
  "title": "Unprocessable Entity",
  "status": 422,
  "code": "context-size-mismatch",
  "detail": "context_size_difficulty is required and must match the selected branch context_size"
}
```

**Cause:** The crypto and mining endpoints require callers to state the context size of the
selected work branch. With `clone_from`, that is the source branch's own size; without it, that
is the live machine size. A mismatched value yields
`context_size_difficulty=N does not match selected branch context_size=M`.

**Fix:** Send the selected branch's `context_size` (or `/status.context_size` when creating from
trunk) as `context_size_difficulty`.

---

## Tip preconditions

`context_size_difficulty` proves the caller selected the intended branch size. It does not prove
the live trunk generation is still the one BNG observed — a header verified while a block
connected could otherwise be checked against the wrong trunk and report success. Commit and
rewind already fail closed on a stale tip; these two optional fields extend the same check to
the endpoints that only *read* the trunk:

| Endpoint | |
| --- | --- |
| `POST /branches` | fork from a known generation |
| `POST /branches/{key}/cxor` | stream against a known generation |
| `POST /crypto/cta_sha256` | verify a header against a known generation |
| `POST /crypto/mine_csha256` | |
| `POST /mining` | |

```jsonc
{
  "expect_height": 812345,
  "expect_block_hash": "00000000000000000000abc...",  // 64 hex chars, case-insensitive
  // ... the endpoint's own fields
}
```

Semantics:

- **Both or neither.** Sending only one is `422`
  (`expect_height and expect_block_hash must be provided together`).
- **Omitting both** preserves the behaviour of every release before `0.5.0`, so existing
  callers are unaffected. New callers should send them.
- **A mismatch is `409`**, with the live tip in `detail`:
  `expected trunk tip 1 (00…aa), but the live trunk is at 2 (00…bb)`. Re-read `GET /status`,
  rebuild the work, and retry.
- **An unlabelled trunk is `409` too.** A machine that has never taken a checkpoint cannot
  satisfy an assertion about one:
  `expected trunk tip 1 (00…aa), but the live trunk has no BNG checkpoint metadata`.

### 409: Orphaned branch on CXOR

A branch marked `orphan: true` is a diff against a trunk generation that no longer exists; CXOR
through it would read today's trunk under yesterday's overlay. The state is explicit and
persisted rather than recomputed from `parent_trunk_hash` equality at every guard:

```json
{
  "type": "about:blank",
  "title": "Conflict",
  "status": 409,
  "code": "branch-orphaned",
  "detail": "branch 1 is explicitly orphaned; cxor is refused"
}
```

The reachable case is a mining job's base branch, which its worker owns for the job's duration
and re-inserts afterwards — possibly after an unrelated commit has cleared the map. A refused
CXOR leaves the branch in place; release it with `DELETE /branches/{key}`.

---

## Validation Rules

### Context Size

- Must be >= 27 (`DEFAULT_CONTEXT_SIZE`, the protocol floor)
- Must be < `usize::BITS` (typically 64 on 64-bit systems)
- When provided in requests, must match the machine's current context size

The floor applies to `POST /admin/context-size` and `POST /admin/reset`. `POST /branches/{key}/cxor`
only checks the upper bound and exact equality with the live size, which the floor already
implies.

### Block Hashes

- Exactly 64 hexadecimal characters
- Compared case-insensitively; stored lowercased
- Applies to `bng_block_hash`, `tip_block_hash`, `back_to_block_hash`, and `expect_block_hash`

### Hex Strings

- Must be valid hexadecimal (0-9, a-f, A-F)
- Case-insensitive
- Must represent an even number of characters (each byte = 2 hex chars)

### Branch Keys

- Must be a valid u64
- Must exist in the machine's branch registry to be referenced

### Payload Size (for CTA-SHA256)

- `payload_hex`: valid hex representing unpadded payload bytes
- CTAM applies SHA-style padding and internal block splitting

### Injection Count

- Optional; defaults to 4
- Range: 0–64 (capped at 64)
- 0 disables injection rounds

## Debugging Tips

### Enable Logging

Set environment variable for debug logging:

```bash
RUST_LOG=ctam=debug cargo run
```

### Check Request/Response

Use `curl -v` to see full HTTP headers:

```bash
curl -v http://127.0.0.1:8080/status
```

### Validate JSON

Use a JSON linter or the `jq` tool:

```bash
echo '{"invalid": json}' | jq .
```

### Inspect OpenAPI Spec

Use the Swagger UI or download the OpenAPI JSON:

```bash
curl http://127.0.0.1:8080/api/v1/openapi.json | jq .
```

## Planned Improvements

- [ ] More detailed error messages with suggested fixes
- [ ] Error catalog with codes (e.g., `E001`, `E002`)
- [ ] Retry-after headers for rate-limited endpoints (future)
- [ ] Request tracing via `X-Request-ID` header
