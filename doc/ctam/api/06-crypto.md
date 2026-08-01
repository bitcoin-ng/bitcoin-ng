# Crypto Endpoints

Advanced cryptographic operations using the CTAM context engine.

| Endpoint                  | Method | Purpose                                              |
| ------------------------- | ------ | ---------------------------------------------------- |
| `/crypto/cta_sha256`      | POST   | One CTA-SHA256 digest over a payload                 |
| `/crypto/mine_csha256`    | POST   | Legacy **blocking** nonce search over a payload      |

## POST /crypto/cta_sha256

Hash data using CTA-SHA256 with optional context injection.

CTA-SHA256 is a context-aware variant of SHA-256 that can inject XOR masks derived from branch operations into SHA-256 rounds.

### Request

```
POST /crypto/cta_sha256
Content-Type: application/json
```

**Body:**
```json
{
  "payload_hex": "48656c6c6f",
  "energy_difficulty": 486604799,
  "context_size_difficulty": 27,
  "injection_rounds_difficulty": 4,
  "clone_from": 1,
  "keep_branch": false,
  "branch_name": "cta_hash_op"
}
```

### Request Fields

- **payload_hex** (string, required) — Hex-encoded unpadded payload bytes
  - May be any length, including 56 bytes, 64 bytes, or multiple blocks worth of data
  - CTAM applies SHA-style padding and splits the result into 64-byte CTA-SHA256 compression blocks internally
  
- **initial_state_hex** (string, optional) — Custom 32-byte initial state (H0..H7)
  - Must be exactly 64 hex characters (32 bytes)
  - If omitted, uses standard SHA-256 IV
  - Useful for chaining hash operations
  
- **injection_rounds_difficulty** (integer, optional) — Number of injection rounds (0..=64)
  - Default: 4
  - Set to 0 to disable injection rounds (standard SHA-256)
  - Capped at 64 (the number of SHA-256 rounds)

- **energy_difficulty** (integer, optional) — Original Bitcoin compact target
  - Accepted on this endpoint for DTO compatibility with mining clients
  - Not used by `POST /crypto/cta_sha256` for nonce search
  - Used by `POST /mining` and the legacy `POST /crypto/mine_csha256`

- **context_size_difficulty** (integer, required) — Requested CTAM difficulty as the selected branch's `context_size` exponent
  - Must match `clone_from`'s branch size when supplied; otherwise the current machine size
  - If it is missing or does not match, the request is rejected with `422`
  - This reflects consensus-controlled CTAM state growth and shrink schedules

- **clone_from** (integer, optional) — Clone source branch key
  - If provided, creates a new branch as a clone of the source
  - If omitted, creates a new branch from the current trunk
  
- **keep_branch** (boolean, optional) — Keep the branch after hashing
  - Default: false (auto-clean)
  - If true, the created/cloned branch is retained and returned in response
  - If false, the branch is removed after hashing (only digest returned)
  
- **branch_name** (string, optional) — Name for the newly created/cloned branch
  - Only observable when `keep_branch` is true; otherwise the branch is discarded

- **expect_height** / **expect_block_hash** (optional, both or neither) — assert the trunk
  generation this work was built for
  - `context_size_difficulty` checks the selected branch's size; this rejects work invalidated
    by a *commit*, which the size field alone cannot see
  - `409` when the live trunk has moved, with the live tip in `detail`
  - See [Tip preconditions](02-auth-errors.md#tip-preconditions)

### Accepted Field Aliases

For compatibility with older mining clients, the deserializer accepts these aliases:

| Canonical name                | Also accepted                                                     |
| ----------------------------- | ----------------------------------------------------------------- |
| `injection_rounds_difficulty` | `injections`, `minor_ctam_difficulty_rounds`                       |
| `energy_difficulty`           | `energy_difficulty_bits`                                           |
| `context_size_difficulty`     | `major_ctam_difficulty_bytes`, `major_ctam_difficulty_context_size`|

Responses always use the canonical names.

### Response

**Status:** 200 OK

```json
{
  "digest_hex": "185f8db32271fe25f561a6fc938b2e264306ec304eda518007d1764826381969",
  "branch_key": 5,
  "branch_kept": false,
  "injection_rounds_difficulty": 4,
  "rounds": 64
}
```

### Response Fields

- **digest_hex** (string) — The 32-byte digest as hex (64 characters)
- **branch_key** (integer) — Key of the branch used for injection (even if auto-cleaned)
- **branch_kept** (boolean) — Whether the branch was retained (true/false based on request)
- **injection_rounds_difficulty** (integer) — Number of injection rounds performed (echoed from request, capped at 64)
- **rounds** (integer) — Number of SHA-256 rounds (always 64)

### Behavior

- **Injection:** If `injection_rounds_difficulty > 0`, the branch is used to derive the new
  working state at the selected rounds
- **Difficulty compatibility:** `energy_difficulty` may be sent by clients, but this endpoint
  performs no nonce search and ignores it
- **Major difficulty check:** `context_size_difficulty` is required and must equal the selected
  source branch's `context_size`, or the live machine size when no source branch is selected
- **Branch creation:** A new branch is always created for the hash operation (either cloned or
  from trunk), and it consumes a branch key even when it is discarded afterwards
- **Auto-cleanup:** If `keep_branch` is false, the branch is dropped after hashing. When it was
  cloned, the source branch is left untouched
- **Retention:** If `keep_branch` is true, the branch is inserted into the registry under
  `branch_key` and can be queried or transformed later
- **Write lock:** The whole request holds the machine write lock

### Error Cases

| Status | Scenario                                                          |
| ------ | ----------------------------------------------------------------- |
| 422    | `payload_hex` is missing or not valid hex                          |
| 422    | `initial_state_hex` is not exactly 32 bytes                        |
| 422    | `context_size_difficulty` is missing                               |
| 422    | `context_size_difficulty` does not match the selected branch size |
| 404    | `clone_from` branch does not exist                                 |
| 409    | `expect_height` / `expect_block_hash` do not match the live trunk  |

**Error Response Example:**
```json
{
  "type": "about:blank",
  "title": "Unprocessable Entity",
  "status": 422,
  "detail": "invalid hex"
}
```

### Validation Rules

- **payload_hex**: Required valid hex; decoded as unpadded payload bytes
- **initial_state_hex**: Valid hex, exactly 32 bytes
- **injection_rounds_difficulty**: Integer between 0 and 64
- **context_size_difficulty**: Must equal the current CTAM machine `context_size`
- **clone_from**: Valid branch key (if provided)

## Injection Details

### What is Injection?

Injection inserts context-derived XOR masks into specified SHA-256 rounds. This allows the hash output to depend on the branch's internal state.

### How It Works

1. **Branch selection:** A branch is created/cloned
2. **Round selection:** Injections are distributed evenly across the 64 SHA-256 rounds
3. **Snapshot:** At each injection round, the working variables `a..h` are serialized big-endian
   into 32 bytes
4. **CXOR:** That snapshot is pushed through the branch's CXOR, which both returns 32 bytes and
   mutates the branch overlay
5. **Reload:** The returned 32 bytes are loaded back into `a..h`

Step 4 is why injection is stateful: each injection advances the branch, so the digest depends
on the branch's whole history, and a branch reused across two hashes will not repeat itself.

### Round Distribution

With `injection_rounds_difficulty = N`, the injected rounds are
`round((i+1) * 64 / N) - 1` for `i` in `0..N`, clamped to `[0, 63]`. Collisions from rounding are
back-filled from round 63 downwards so exactly `N` distinct rounds are always chosen. Injection
happens *after* the round's normal computation.

**Example:** `N = 4` injects at 0-indexed rounds 15, 31, 47, and 63 (the last round of each
quarter). `N = 64` injects after every round; `N = 0` disables injection entirely, making the
endpoint bit-exact with standard SHA-256.

### Performance

- 0 injection rounds: Fast (standard SHA-256)
- 1-4 injection rounds: Reasonable overhead
- 32-64 injection rounds: Significant overhead (one mask per round or every other round)

---

## POST /crypto/mine_csha256

Synchronous nonce search. Enumerates `nonce_start..=nonce_end`, evaluating CTA-SHA256 once per
nonce, and returns as soon as a digest meets the compact target derived from `energy_difficulty`
— or when the range is exhausted.

The digest is read as a **little-endian** 256-bit integer (byte 0 least significant), matching
Bitcoin Core, and must be less than or equal to the target. `POST /mining` applies the same rule
— it is the same comparator. In `digest_hex` the significant end is on the **right**, so a
winning digest ends in zeros rather than starting with them.

This is the **legacy blocking** form of mining. The request occupies the machine write lock for
the entire search, so it is only practical for small ranges. New clients should use
[`POST /mining`](07-mining.md), which starts a job and returns immediately.

### Request

Identical to the `/mining` request body — see
[Mining Request Fields](07-mining.md#mining-request-fields).

```json
{
  "payload_hex": "1111111111111111111111111111111100000000",
  "nonce_offset": 16,
  "nonce_start": 0,
  "nonce_end": 1000,
  "energy_difficulty": 545259519,
  "context_size_difficulty": 27,
  "injection_rounds_difficulty": 4,
  "keep_branch": false
}
```

### Response

**Status:** 200 OK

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

When the range is exhausted without a hit, `found` is `false`, `digest_hex` and `winning_nonce`
are `null`, and `attempts` equals the full range size.

### Behavior

- **Fresh base per nonce:** Every attempt clones the base branch, so the outcome does not depend
  on attempt ordering
- **Early exit:** The loop stops at the first winning nonce; `attempts` counts only what ran
- **Branch retention:** Only a *winning* branch can be kept, and only when `keep_branch` is true.
  An exhausted range never keeps a branch, so `branch_kept` is `false`
- **No job registry:** Unlike `/mining`, this call creates no job and cannot be polled or stopped

### Error Cases

Same as `/mining`, minus the job-related ones — see
[Mining Error Cases](07-mining.md#mining-error-cases). There is no `409`: this endpoint does not
check for a running mining job.

---

## Common Workflows

All examples read the live context size first, because `context_size_difficulty` is required and
must match exactly.

```bash
CTX=$(curl -s http://127.0.0.1:8080/status | jq .context_size)
```

### 1. Standard SHA-256 Hash

With `injection_rounds_difficulty: 0`, CTA-SHA256 is bit-exact with SHA-256.

```bash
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
# Create and set up a branch first
BRANCH=$(curl -s -X POST http://127.0.0.1:8080/branches | jq .new_branch_key)

# Perform some operations on the branch
curl -s -X POST http://127.0.0.1:8080/branches/$BRANCH/cxor \
  -H "Content-Type: application/json" \
  -d "{
    \"context_size\": $CTX,
    \"stream\": [\"deadbeef\", \"cafebabe\"]
  }" > /dev/null

# Hash with context injection from a clone of that branch
curl -X POST http://127.0.0.1:8080/crypto/cta_sha256 \
  -H "Content-Type: application/json" \
  -d "{
    \"payload_hex\": \"48656c6c6f\",
    \"context_size_difficulty\": $CTX,
    \"injection_rounds_difficulty\": 4,
    \"clone_from\": $BRANCH
  }"
```

### 3. Hash Chaining with Custom State

```bash
# First hash
STATE=$(curl -s -X POST http://127.0.0.1:8080/crypto/cta_sha256 \
  -H "Content-Type: application/json" \
  -d "{
    \"payload_hex\": \"68656c6c6f\",
    \"context_size_difficulty\": $CTX,
    \"injection_rounds_difficulty\": 0
  }" | jq -r .digest_hex)

echo "First hash: $STATE"

# Second hash, using the first digest as initial state
RESULT=$(curl -s -X POST http://127.0.0.1:8080/crypto/cta_sha256 \
  -H "Content-Type: application/json" \
  -d "{
    \"payload_hex\": \"776f726c64\",
    \"initial_state_hex\": \"$STATE\",
    \"context_size_difficulty\": $CTX,
    \"injection_rounds_difficulty\": 0
  }" | jq -r .digest_hex)

echo "Chained hash: $RESULT"
```

### 4. Preserve Branch for Later Analysis

```bash
curl -X POST http://127.0.0.1:8080/crypto/cta_sha256 \
  -H "Content-Type: application/json" \
  -d "{
    \"payload_hex\": \"7465737464617461\",
    \"context_size_difficulty\": $CTX,
    \"injection_rounds_difficulty\": 8,
    \"keep_branch\": true,
    \"branch_name\": \"preserved_hash_branch\"
  }" | jq .
```

Then query the retained branch with the `branch_key` from the response:

```bash
curl http://127.0.0.1:8080/branches/$BRANCH_KEY | jq .
```

---

## Testing & Verification

### Verify Against Standard SHA-256

With zero injection rounds, CTAM must reproduce standard SHA-256 exactly. This is asserted in
`src/crypto/cta_sha256.rs` for injection counts 0, 1, 2, 4, 8, 16, 32, and 64 using the identity
provider.

```bash
# CTAM, no injection rounds
CTAM_HASH=$(curl -s -X POST http://127.0.0.1:8080/crypto/cta_sha256 \
  -H "Content-Type: application/json" \
  -d "{
    \"payload_hex\": \"48656c6c6f\",
    \"context_size_difficulty\": $CTX,
    \"injection_rounds_difficulty\": 0
  }" | jq -r .digest_hex)

# System sha256sum over the same bytes ("Hello")
SYSTEM_HASH=$(echo -n "Hello" | sha256sum | awk '{print $1}')

echo "CTAM:   $CTAM_HASH"
echo "System: $SYSTEM_HASH"
# These must be identical.
```

---

## Notes

- All inputs and outputs are hex-encoded
- Padding is applied by CTAM and follows the SHA-256 standard: `message || 0x80 || zero padding
  || bit length (64-bit BE)`, split into 64-byte compression blocks
- Initial state defaults to the SHA-256 IV if not provided: `6a09e667 bb67ae85 3c6ef372 a54ff53a
  510e527f 9b05688c 1f83d9ab 5be0cd19`
- Injection rounds are non-standard and break SHA-256 compatibility; for standard hashing, use
  `injection_rounds_difficulty: 0`
- `rounds` in responses is the SHA-256 round count and is always 64

## Related

- [Branch Operations](05-branch-operations.md) — CXOR transformations
- [Mining Endpoints](07-mining.md) — Job-oriented nonce search
- [Data Models](08-data-models.md) — Request/response schemas
- [State algebra](../state-algebra.md) — CXOR, injection rounds, and seed continuation
