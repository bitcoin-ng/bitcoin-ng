# Mining Endpoints

Mining is exposed as a job-oriented API under `/mining`. This avoids long-running HTTP requests for large nonce ranges.

Phase 1 supports one running mining job at a time. The registry holds at most one job: starting a
new one replaces whatever was there, so a finished job stays visible only until the next start.

Job ids are strings, allocated as the previous id plus one, starting at `"1"`.

## GET /mining

Return the current mining job registry.

**Response:**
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

`jobs` is empty when no mining job has been created.

## POST /mining

Start a mining job and return immediately.

```
POST /mining
Content-Type: application/json
```

**Body:**
```json
{
  "payload_hex": "00000000000000000000000000000000",
  "nonce_offset": 0,
  "nonce_start": 0,
  "nonce_end": 1000,
  "energy_difficulty": 545259519,
  "context_size_difficulty": 27,
  "injection_rounds_difficulty": 16,
  "keep_branch": false
}
```

**Response:**
```json
{
  "job_id": "1",
  "status": "running",
  "found": false,
  "digest_hex": null,
  "winning_nonce": null,
  "attempts": 0,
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

## GET /mining/{job_id}

Poll a mining job.

**Response when completed and found:**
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

## POST /mining/{job_id}/stop

Request cooperative stop. No request body is needed. The worker checks the stop flag between
nonce chunks of 1024.

If the job is still running, the immediate response may still show `"status": "running"`. Poll `GET /mining/{job_id}` until it reports `"stopped"`. If the job already completed or failed, its terminal status is returned unchanged.

## Mining Request Fields

- **payload_hex** (string, required) — Hex-encoded mining payload bytes before SHA-style padding and internal CTA block splitting
  - May be shorter or longer than 64 bytes
  - The server pads and splits these bytes into 64-byte CTA-SHA256 compression blocks internally
  - A 4-byte nonce is written into these bytes before each attempt

- **nonce_offset** (integer, required) — Byte offset of the nonce inside `payload_hex`
  - Must leave room for 4 nonce bytes within the supplied payload bytes
  - The nonce is written in little-endian order before CTAM pads and splits the payload into compression blocks

- **nonce_start** (integer, required) — First nonce in the inclusive search range

- **nonce_end** (integer, required) — Last nonce in the inclusive search range
  - Must be greater than or equal to `nonce_start`

- **energy_difficulty** (integer, required) — Original Bitcoin compact target
  - Used to derive the energy-lane target for digest comparison
  - The digest is compared as a **little-endian** 256-bit integer (byte 0 least significant),
    matching Bitcoin Core. See [Energy target](#mining-behavior) below

- **context_size_difficulty** (integer, required) — Requested CTAM difficulty as the selected branch's `context_size` exponent
  - Must match `clone_from`'s branch size when supplied; otherwise the current machine size
  - If it does not match, the request is rejected as a bad argument
  - This value represents the CTA address-space exponent, not a byte count

- **injection_rounds_difficulty** (integer, optional) — CTA-SHA256 injection rounds
  - Capped at 64 (the number of SHA-256 rounds)

- **initial_state_hex** (string, optional) — Custom 32-byte initial state (H0..H7)

- **expect_height** / **expect_block_hash** (optional, both or neither) — assert the trunk
  generation this job is for
  - `context_size_difficulty` checks the selected branch's size; this rejects a job invalidated
    by a *commit*
  - `409` when the live trunk has moved. See
    [Tip preconditions](02-auth-errors.md#tip-preconditions)

- **clone_from** (integer, optional) — Clone source branch key

- **keep_branch** (boolean, optional) — Keep only the winning branch after a successful search
  - Failed, stopped, and exhausted searches do not keep branches

- **branch_name** (string, optional) — Optional name for the new working branch

## Mining Status Values

| Status | Meaning |
| ------ | ------- |
| running | Worker is still searching |
| completed | Search reached a terminal result, either found or exhausted |
| stopped | Stop was requested and honored at a chunk boundary |
| failed | Job failed validation or execution after start |

For `completed`, inspect `found` to distinguish a winning nonce from an exhausted range.

## Mining Behavior

- **Nonce loop:** The worker writes each nonce into the requested payload bytes, pads and splits them internally, and evaluates CTA-SHA256 over the resulting block sequence once per nonce
- **Chunking:** The range is processed in chunks of 1024 nonces. `attempts` and the stop flag are
  reconciled at chunk boundaries, so a poll can lag the true count by up to one chunk
- **Progress logging:** The worker logs rate and percentage every 1,000,000 attempts or every
  5 seconds, whichever comes first
- **Lock behavior:** The worker holds only a *read* lock while hashing a chunk, so status polls
  stay responsive. It briefly takes the write lock between chunks
- **Interlocked mutation is blocked:** A running job rejects either rewind-aware commit,
  `POST /admin/context-size`, and `POST /admin/state/load` with `409`; creating the rewound
  branch remains safe
- **Energy target:** Each digest is compared against the compact target derived from
  `energy_difficulty`. The digest is read as a **little-endian** 256-bit integer — byte 0 is the
  least significant, exactly how Bitcoin Core reads a block hash — and must be less than or equal
  to the target. In `digest_hex` the significant end is therefore on the **right**: a winning
  digest ends in zeros rather than starting with them. (Before `0.5.1` the digest was read
  big-endian; that was a bug, fixed in lockstep with the BNG verifier)
- **Major CTAM difficulty:** `context_size_difficulty` is required and must equal the selected
  source branch size, or the live machine size when no source branch is selected
- **Minor CTAM difficulty:** The search uses `injection_rounds_difficulty` as the injection cadence
- **Branch stability:** Each nonce attempt starts from the same base CTAM branch state so the search does not depend on attempt ordering
- **Winning branch retention:** Only the winning branch may be retained, and only if `keep_branch` is true
- **Single active job:** Starting a second job while one is running returns `409 Conflict`

## Mining Error Cases

| Status | Scenario |
| ------ | -------- |
| 404 | `GET /mining/{job_id}` or stop request references an unknown job |
| 409 | `POST /mining` while another job is running |
| 409 | `expect_height` / `expect_block_hash` do not match the live trunk |
| 422 | `payload_hex` is not valid hex |
| 422 | `nonce_offset` does not fit 4 bytes inside the supplied payload bytes |
| 422 | `nonce_start > nonce_end` |
| 422 | `energy_difficulty` encodes an invalid compact target |
| 422 | `context_size_difficulty` does not match the selected branch size |
| 404 | `clone_from` branch does not exist |

## Legacy POST /crypto/mine_csha256

`POST /crypto/mine_csha256` remains available as a synchronous compatibility endpoint. It accepts the same mining request payload and returns the same terminal mining fields, but the request performs the full nonce search before responding.

Differences from `/mining`:

- It creates no job, so there is nothing to poll or stop
- It holds the machine **write** lock for the whole search, blocking every other request
- It does not check for a running job, so it has no `409` case

New clients should use `/mining` so long searches can be started, polled, and stopped without relying on one blocking HTTP request. See
[Crypto Endpoints](06-crypto.md#post-cryptomine_csha256) for the full response shape.

## Related

- [Crypto Endpoints](06-crypto.md) — CTA-SHA256 hashing
- [Data Models](08-data-models.md) — Request/response schemas
- [Examples](09-examples.md) — Practical mining workflows
