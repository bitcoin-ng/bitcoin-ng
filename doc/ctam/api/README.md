# CTAM REST API Documentation

**Version: CTAM 0.7.2.** This directory is a client-reference snapshot copied from the CTAM
0.7.2 source tree. Start with the BNG integration and state-transition model in
[`../README.md`](../README.md), then use these pages for route and DTO details. See
[`SYNC.md`](SYNC.md) for the upstream path, local cross-reference adaptations, and refresh
procedure.

> **0.7.0 is a coupled release.** `trunk_key: u64` became a chained 32-byte `trunk_hash`
> (CTAM-0008); both the wire contract and the on-disk format changed. A 0.7.0 server does not
> interoperate with a node built against 0.6.0, and a 0.6.0 state directory will not load — there
> is no migration, by design.

> **0.7.1 splits the two identities.** `/status` gained `network_s0_hash`, a per-network constant
> that never moves — the handshake value. `trunk_hash` keeps only the job it can actually do:
> naming the trunk's *position*. 0.7.0's S0 was a function of the live `context_size`, which
> retargeting moves, so it could never have identified a network. Wire-compatible with 0.7.0 apart
> from the added field, and no format bump. See
> [the handshake](03-admin.md#network-identity-handshake) and
> [Trunk identity](08-data-models.md#trunk-identity-the-cross-repo-encoding).

> **0.7.2 makes `S0` a rewind target.** The first commit after a reset is now rewindable: its
> parent is `S0`, a state rather than a block, so the target is named by **null**
> `back_to_height`/`back_to_block_hash` and `/status` advertises it with the new
> `rewind_can_reach_s0`. `rewind_usable_depth` is one larger wherever that operand is still
> retained. Additive on the wire, no format bump, and a client that never sends null sees no
> change. See [Rewinding to `S0`](04-branches.md#rewinding-to-s0).

This directory contains comprehensive documentation for the CTAM REST API.

## Documentation Structure

- **[Overview](01-overview.md)** — High-level introduction to the API, base URLs, and general concepts
- **[Authentication & Errors](02-auth-errors.md)** — Error handling, status codes, and error responses
- **[Admin Endpoints](03-admin.md)** — Status, health, context size, reset, persisted state
- **[Branch Endpoints](04-branches.md)** — Branch lifecycle management (create, list, query, rewind, release)
- **[Branch Operations](05-branch-operations.md)** — CXOR transformations and branch commits
- **[Crypto Endpoints](06-crypto.md)** — CTA-SHA256 hashing with context injection
- **[Mining Endpoints](07-mining.md)** — Job-oriented nonce search and worker control
- **[Data Models](08-data-models.md)** — Complete reference for request/response DTOs
- **[Examples](09-examples.md)** — Practical usage examples with curl and Python

## Quick Links

- [API Base URL](#api-base-url)
- [Server Status](#checking-server-status)
- [OpenAPI/Swagger](#openapi--swagger)

### API Base URL

```
http://127.0.0.1:8080
```

The API is currently unversioned but is planned to be organized under `/api/v1` (see [Overview](01-overview.md#versioning)).

### Checking Server Status

```bash
curl http://127.0.0.1:8080/health
```

### OpenAPI & Swagger

- **Swagger UI:** http://127.0.0.1:8080/api/v1/docs
- **OpenAPI JSON:** http://127.0.0.1:8080/api/v1/openapi.json

(Documentation availability depends on `config.toml` settings; see [Overview](01-overview.md#documentation-access).)

## Key Concepts

### Trunk and Branches

CTAM uses a **tree-like branching model** similar to version control:

- **Trunk** → The canonical state (main chain equivalent)
- **Branches** → Temporary or experimental states derived from trunk
- **Commit** → Promotes a branch to become the new trunk

Each state is a large bitspace (`2^context_size` bits).

### Context Size

The **context size** is an exponent: a context of size `N` represents a bitspace of `2^N` bits.

- Set at machine initialization via the `--init-cxt-size` flag (default and protocol floor: 27)
- A persisted checkpoint's context size wins over `--init-cxt-size` on startup
- Can be resized at runtime via the `/admin/context-size` endpoint
- Affects all branches and CXOR operations; requests carrying a stale size are rejected with 422

### CXOR (Context XOR)

CXOR is a transformation primitive that:
- Consumes hex-encoded input as one contiguous bit stream
- Derives a context index from a sliding window over the preceding input bits
- XORs each input bit against the state bit at that index, writing back only on a change
- Updates the branch overlay (the trunk stays read-only) and returns the result as hex

### Trunk vs. Branch Storage

A branch is a **sparse overlay**, not a copy: it stores only the bits that differ from the trunk,
and reads fall through to the trunk. Creating a branch is therefore cheap regardless of
`context_size`. A commit folds the overlay into the trunk with XOR — which is what makes
[branch rewind](04-branches.md#post-brancheskeyrewind) possible, since XOR is its own inverse.

### CTA-SHA256

A context-aware variant of SHA-256 that:
- Accepts optional branch cloning and custom initial states
- Injects context-derived XOR masks into SHA-256 rounds (via CXOR operations)
- Optionally retains the created/cloned branch after hashing

### Mining Worker

Mining uses a start/poll/stop job API under `/mining`:
- `POST /mining` starts a nonce search and returns a `job_id`
- `GET /mining/{job_id}` polls progress and terminal results
- `POST /mining/{job_id}/stop` requests cooperative stop

### State Persistence

CTAM checkpoints to the `--state-path` directory (`trunk.bin`, `branches.bin`,
`committed_branches.bin`) on commit, resize, and state load. `GET /admin/state` reports
what is on disk without loading it; `POST /admin/state/save` forces a checkpoint and surfaces
I/O errors that the commit path can only record.

## Getting Started

1. Start the CTAM server: `cargo run -- --config config.toml`
2. Verify it's running: `curl http://127.0.0.1:8080/health`
3. Check status: `curl http://127.0.0.1:8080/status`
4. Create a branch: `curl -X POST http://127.0.0.1:8080/branches`

See [Examples](09-examples.md) for detailed workflows.
