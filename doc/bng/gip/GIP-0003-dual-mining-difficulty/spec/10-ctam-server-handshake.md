# 10 — CTAM server handshake

**The protocol defines `S0` as the network identity.** That is a design property, not a role
inferred from how `S0` happens to be used.

Consequently `S0` is derived exclusively from immutable network-defining parameters:

* network tag,
* seed blob digest,
* seeding flag,
* floor context size.

It must not depend on any value that moves as the chain progresses. In particular, using the
*current* (retargeted) context size would make `S0` chain-state-dependent and would break the
network-identity contract.

For a given network `S0` is therefore a fixed constant, shared by every BNG node and every CTAM
server. Each side derives it independently from its own configuration; neither side adopts the
value the other reports.

At startup the node compares its own `S0` against the one the CTAM server publishes. A mismatch
means the server is configured for a different network, and the node refuses to start against it.

This check is independent of the current trunk position, so it stays valid after commits and
throughout normal operation. It replaces the `trunk_hash == S0` test, which only identifies the
network while the trunk still sits at its initial, uncommitted state.

## How `S0` is computed

    S0 = SHA256(SHA256(tag) || SHA256(tag) || floor_context_size:u64le || blob[32] || init_b0_with_random_blob_seed:u8)

Four inputs, all per-network constants:

| Input | BNG source | CTAM source |
|---|---|---|
| network tag | `params.ctam_trunk_s0_tag` | `TAG_TRUNK_S0` (`state/identity.rs`) |
| floor context size | `CtamRestClient::MIN_MAJOR_CONTEXT_SIZE` (pinned 27) | `machine::DEFAULT_CONTEXT_SIZE` (27) |
| seed blob digest | `params.ctam_resize_seed_blob_sha256` | `Machine::resize_seed_blob_sha256` |
| seeding flag, B_0 is the blob | `params.ctam_init_b0_with_random_blob_seed` (true) | `init_b0_with_random_blob_seed` (`ctam_proto/identity.py`) |

Nothing in BNG's derivation is read from the server. That is what makes the value an identity:
BNG computes it before the connection exists, and a server on another network cannot produce a
matching one no matter what it reports about itself.

## The handshake

It takes place at node initialization (`init.cpp`), once, before anything else touches the CTAM
server. The node computes `S0` trunk hash (aka network_s0_hash)  from its own chain parameters and reads the server's from
`GET /status`; the server derived that value the same way, from its own configuration.

Three outcomes, and **no answer is not a wrong answer** — the two failures are different and are
handled differently:

* **Match** — the node continues to initialize and proceeds to normal operation. The check is not
  repeated; `S0` cannot change while either process is running.
* **No connection** — the server is not up yet, or not up at this endpoint. Nothing has been
  compared, so nothing is known to be wrong: the node **retries**. Operators start the two
  processes in whatever order, and a server still coming up is an ordinary condition, not a
  misconfiguration. Only after the retries are exhausted does the node give up, and the error it
  reports is "no CTAM server at `<endpoint>`" — never an identity error.
* **Mismatch** — the node **PANICs**: it refuses to start with that server. No retry, no fallback,
  no negotiation, and no operating mode in which a node runs against a server whose `S0` differs
  from its own. Retrying is pointless because the answer will not change: the two are configured
  for different networks, and every block id that server produces would be wrong for this chain.
  Only an operator editing configuration can fix it, so the node stops and says which of the four
  inputs to look at.

A server that answers but does not report `S0` is a pre-handshake server. That is an answer, and
it is the wrong one — treat it as a mismatch, not as a missing connection.


## Implementation — CTAM

1. `Machine::network_s0_hash()` in `src/state/machine.rs`:
   `identity::trunk_hash_s0(DEFAULT_CONTEXT_SIZE, &self.resize_seed_blob_sha256_bytes,
   self.seed_empty_trunk_from_resize_seed_blob)`. The floor size is pinned, always.

   **Do not implement this on top of `initial_trunk_hash()`, and do not copy its shape.** That
   function is broken: it recomputes at `self.context_size`, so it moves when the trunk is
   resized, while `trunk_hash` was written at the size in force when it was set. A value that
   follows chain state cannot be a network identity. Its doc comment argues the opposite — that
   comment is a rationalization, not a design statement, and it is not authority for anything here.
2. Add `network_s0_hash: String` (64-char lowercase hex) to `MachineStatus` in
   `src/server/rest/dto.rs`, fill it in `get_status()` (`src/server/rest/admin.rs`), and add it to
   the schema and the `required` list in `src/server/rest/docs.rs`.
3. Tests: `network_s0_hash` is unchanged across a resize and across commits, while `trunk_hash` moves;
   it differs when the seed blob digest or the seeding flag differs. Pin the regtest value as a
   fixed vector, so an accidental preimage change fails here and not only cross-repo.

## Implementation — BNG

1. `StatusResult` gains `CtamTrunkHash network_s0_hash` (`src/crypto/ctam_client.h`), parsed with
   `RequireJSONTrunkHash` in `src/crypto/ctam_client.cpp`. Required, not optional: a server that
   omits it is a pre-handshake server and must fail loudly.
2. `node::CheckCtamNetworkIdentity(const CtamRestClient::StatusResult&, const Consensus::Params&)`
   in `src/node/ctam_sync.{h,cpp}`, beside `CtamIsAtInitialState()`. It compares
   `status.network_s0_hash` against
   `ComputeCtamS0(params.ctam_trunk_s0_tag, CtamRestClient::MIN_MAJOR_CONTEXT_SIZE,
   params.ctam_resize_seed_blob_sha256, params.ctam_init_b0_with_random_blob_seed)`.
3. Call it once in `src/init.cpp`, immediately after `node.ctam_mining` is constructed
   (`CtamMiningBackend`, ~line 1309) and before anything else touches the server. One `GET /status`.
   On mismatch return `ChainstateLoadStatus::FAILURE_FATAL` with both hex values and the four
   inputs in the message — the operator's next step is to fix a config file, so name the fields.
   A transport failure is not that: it retries, and only a give-up reports "no CTAM server at
   `<endpoint>`". Mismatch never retries.
4. `CtamStatusIsAtInitialState()` keeps its current meaning and its current use in
   `CtamIsAtInitialState()`. Only its role as a *network* check goes away, so drop that caveat
   from its comment and point at `CheckCtamNetworkIdentity()`.
5. Tests: unit coverage in `src/test/bng/ctam_initial_state_tests.cpp` (matching identity accepted;
   foreign blob, flipped seeding flag, and foreign tag each rejected; identity survives a resize
   and a commit). Extend `test/functional/ctam_trunk_s0_identity.py`, which already computes
   regtest's `S0` in pure Python, to assert the same value against `network_s0_hash` after mining.
