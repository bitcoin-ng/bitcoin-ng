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

All errors are returned in **RFC 7807 Problem Details** format:

```json
{
  "type": "about:blank",
  "title": "Not Found",
  "status": 404,
  "detail": "Branch not found"
}
```

### Error Fields

- **type** — Problem type URI (currently `about:blank`)
- **title** — Human-readable title (e.g., "Not Found")
- **status** — HTTP status code (numeric)
- **detail** — Detailed error message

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
  "detail": "Branch is orphaned; cannot commit"
}
```

**Cause:** The branch is orphaned (its parent is no longer the trunk), or it does not exist. The
commit endpoint reports a missing branch as `409`, not `404`.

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
  "detail": "context_size_difficulty is required and must match the live CTAM context_size"
}
```

**Cause:** The crypto and mining endpoints require callers to state the context size they
believe is live, so stale work is rejected explicitly rather than silently producing digests
against a resized bitspace. A mismatched value yields
`context_size_difficulty=N does not match current CTAM context_size=M`.

**Fix:** Read `context_size` from `GET /status` and send it as `context_size_difficulty`.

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
