# API Overview

## Introduction

The CTAM REST API provides programmatic access to the Context Transformation Algorithm Machine—a stateful context engine with branching and commit semantics. It is designed to serve as both a standalone service and as a companion to Bitcoin Core for exploring alternative mining algorithms.

## Base URL

```
http://127.0.0.1:8080
```

The server binds `127.0.0.1` on port 8080 by default. The port comes from the `--port` CLI flag:

```bash
ctam --serve rest --port 8080
```

**Note:** the listen port is a CLI-only setting. A `[rest] port` key in `config.toml` is parsed
but ignored — only the `[rest.docs]` subsection is read from that table. The bind address is not
configurable and is always loopback.

## Versioning

The API is currently **unversioned** (endpoints are at root level, e.g., `/health`, `/branches`).

**Planned:** Endpoints will be organized under `/api/v1` in a future release, with an optional legacy mirror for backward compatibility (see TODO `[CTAM-API-0012]`).

## Documentation Access

### Swagger UI

If documentation is enabled, access the interactive API browser at:

```
http://127.0.0.1:8080/api/v1/docs
```

Configuration (in `config.toml`):

```toml
[rest.docs]
enabled = true              # default: true in debug, false in release
base_path = "/api/v1"       # prefix for doc routes
spec_path = "/openapi.json" # OpenAPI spec endpoint
ui_path = "/docs"           # Swagger UI endpoint
```

### OpenAPI JSON

The raw OpenAPI 3.0 specification is available at:

```
http://127.0.0.1:8080/api/v1/openapi.json
```

## HTTP Methods

The API uses standard HTTP methods:

| Method | Purpose                    |
| ------ | -------------------------- |
| GET    | Retrieve resource(s)       |
| POST   | Create resource or action  |
| PUT    | Replace resource (planned) |
| DELETE | Remove resource (planned)  |

## Content Type

All requests and responses use `application/json`:

- **Request:** Include `Content-Type: application/json` header when sending JSON bodies
- **Response:** All responses have `Content-Type: application/json` or `application/problem+json` (for errors)

## Authentication

**Currently:** No authentication. All endpoints are public.

**Planned:** Support for API keys or mutual TLS (see design documents).

## Server Configuration

The server takes settings from CLI flags and, optionally, a `--config` file (`.toml`, `.yaml`,
or `.yml`).

### CLI flags

| Flag                       | Default        | Purpose                                                |
| -------------------------- | -------------- | ------------------------------------------------------ |
| `--serve <rest\|grpc>`     | `rest`         | Serve mode. `grpc` is not implemented and exits 1       |
| `--port <u16>`             | `8080`         | REST listen port on `127.0.0.1`                         |
| `--state-path <path>`      | `./state.bin`  | State directory (trunk, branches, committed branches)   |
| `--state-load-root <path>` | unset          | Root that an explicit `POST /admin/state/load` path must resolve under. Unset forbids loading from anywhere but `--state-path` |
| `--init-cxt-size <exp>`    | `27`           | Initial context size exponent (bitspace = 2^exp)        |
| `--rewind-history-depth <blocks>` | unset   | LIFO depth of retained rewind operands. Overrides the config file key; falls back to `288` when neither is given |
| `--config <file>`          | unset          | Optional config file                                    |

### Config file keys

Keys actually read by the server:

```toml
serve = "rest"
state_path = "./state.bin"
state_load_root = "/var/lib/ctam"
init_cxt_size = 27
resize_seed_blob_path = "./minrndseed.blob"
always_preseed_random_state = true
# LIFO depth of retained committed branches available for branch rewind
rewind_history_depth = 288
# Maximum retained journal backing spread above the live logical size
max_backing_drift_bits = 2

[rest.docs]
enabled = true              # default: true in debug builds, false in release
base_path = "/api/v1"       # prefix for doc routes
spec_path = "/openapi.json" # OpenAPI spec endpoint
ui_path = "/docs"           # Swagger UI endpoint
```

`serve`, `state_path`, and `init_cxt_size` from the file override the corresponding CLI values;
`state_load_root` and `rewind_history_depth` are used only when the corresponding CLI flag is absent. `--port` is **not** overridable from
the file. A `[grpc]` table is likewise ignored.

**State continuity:** if `--state-path` already holds a checkpoint, the persisted context size
wins over `--init-cxt-size`.

## Rate Limiting

**Currently:** No rate limiting. All clients are treated equally.

## Pagination

**Currently:** Not implemented. List endpoints return all items.

**Example:** `GET /branches` returns all branches in a single response.

## Timeouts

- **Request timeout:** No explicit timeout (depends on underlying Axum/Tokio configuration)
- **Operation timeout:** Some operations (e.g., large CXOR streams) may take time; ensure client timeout is sufficient

## CORS

**Currently:** Not configured. If needed, can be enabled via Axum middleware in future releases.

## Core Concepts

### State Model

CTAM maintains a **tree-like state**:

- **Trunk** — The canonical state; essentially a large bit array (`BitVec`)
- **Branches** — Temporary or experimental states, overlaid on the trunk via sparse key–value entries

Each branch and the trunk are independently queryable and can be transformed.

### Context Size

The **context size** is stored as an exponent `N`, representing a bitspace of `2^N` bits.

- **Minimum:** 27 (`DEFAULT_CONTEXT_SIZE`, the protocol floor — a 16 MiB bitspace)
- **Maximum:** `usize::BITS - 1` (typically 63 on 64-bit systems)

Requests below the floor or at/above `usize::BITS` are rejected with `422`. Operations that
carry an expected context size (`context_size` on CXOR, `context_size_difficulty` on the crypto
and mining endpoints) fail with `422` on any mismatch with the live value.

### Unique Identifiers

- **Trunk key** — The trunk *generation*, not a fixed id. It starts at `0` and advances to the
  key of each committed branch; a rewind restores the previous generation
- **Branch keys** — Unique u64 identifiers, allocated as `max(existing key) + 1` starting at `1`.
  Keys restart from `1` whenever the registry is cleared (commit, rewind, reset, state load)

## Server Status

Check server health and status:

### Health Check

```
GET /health
```

Returns minimal health info (OK status and current context size).

### Status

```
GET /status
```

Returns detailed machine status (CTAM version, branch count, trunk key, etc.).

See [Admin Endpoints](03-admin.md) for details.

## Endpoint Categories

The API is organized into four categories:

### 1. Admin Endpoints

System-level operations: health, status, context size, trunk reset, persisted state.

- `GET /health` — Health check
- `GET /status` — Full machine status
- `GET /admin/context-size` — Get current context size
- `POST /admin/context-size` — Resize context
- `POST /admin/reset` — Reinitialize live state at a context size
- `GET /admin/state` — Inspect the persisted checkpoint without loading it
- `POST /admin/state/save` — Force a checkpoint
- `POST /admin/state/load` — Load a checkpoint into the running daemon

See [Admin Endpoints](03-admin.md).

### 2. Branch Endpoints

Branch lifecycle management: list, create, query, rewind, release, and commit individual
branches.

- `POST /branches/{key}/rewind` — Materialise an earlier checkpoint without changing the trunk

- `GET /branches` — List all branches
- `POST /branches` — Create a new branch
- `GET /branches/{key}` — Get branch info
- `DELETE /branches/{key}` — Release a branch
- `DELETE /branches` — Release every live branch
- `POST /branches/{key}/clone` — Clone a branch
- `POST /branches/{key}/cxor` — CXOR transformation
- `POST /branches/{key}/commit` — Commit branch to trunk

See [Branch Endpoints](04-branches.md) and [Branch Operations](05-branch-operations.md).

### 3. Crypto Endpoints

Advanced cryptographic operations: CTA-SHA256 with context injection.

- `POST /crypto/cta_sha256` — Hash with optional context injection and branching
- `POST /crypto/mine_csha256` — Legacy **blocking** nonce search (holds the write lock for the
  whole range)

See [Crypto Endpoints](06-crypto.md).

### 4. Mining Endpoints

Job-oriented mining control. These endpoints replace the old blocking mining request shape for long nonce searches.

- `GET /mining` — List current mining jobs
- `POST /mining` — Start a mining job
- `GET /mining/{job_id}` — Poll a mining job
- `POST /mining/{job_id}/stop` — Request cooperative stop

See [Mining Endpoints](07-mining.md).

## Typical Workflow

1. **Check status** — `GET /status`
2. **Create a branch** — `POST /branches`
3. **Perform transformations** — `POST /branches/{key}/cxor`
4. **Commit to trunk** — `POST /branches/{key}/commit`

Or use CTA-SHA256 for hashing with injection rounds:

1. **Hash with context** — `POST /crypto/cta_sha256` with optional branch injection

Or use the mining worker for nonce search:

1. **Start mining** — `POST /mining`
2. **Poll status** — `GET /mining/{job_id}`
3. **Stop if needed** — `POST /mining/{job_id}/stop`

See [Examples](09-examples.md) for practical workflows.

## Rate Limits, Quotas, and Policies

- **No rate limiting** currently enforced
- **No connection limits** currently enforced
- **State persistence** happens automatically on commit, resize, rewind, and state load. It is
  best-effort on the commit path: a failed write surfaces as `state_in_sync: false` on `/status`
  rather than a rejected commit. `POST /admin/state/save` is the way to force a checkpoint and
  see I/O errors directly
- **Concurrency:** every mutating endpoint takes a single machine-wide write lock, so requests
  serialize. Long operations (resize, `mine_csha256`, large CXOR streams) block everything else;
  `/mining` exists precisely to avoid that for nonce search

## Further Reading

- [Data Models](08-data-models.md) — Request and response schemas
- [Error Handling](02-auth-errors.md) — Status codes and error formats
- [Examples](09-examples.md) — Practical usage examples
- [State algebra](../state-algebra.md) — CXOR, the sliding context window, and the commit/rewind algebra
- [BNG integration model](../README.md) — Client-side state transitions and component responsibilities
