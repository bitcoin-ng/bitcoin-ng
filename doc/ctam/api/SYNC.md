# API snapshot provenance

The nine numbered pages plus `README.md` in this folder start from the CTAM server's own API
reference. Local changes are limited to the version banner, links to vendored BNG material, and
the code-verified clarifications listed below.

| | |
|---|---|
| Upstream tree | `ctam/doc/api/` in the CTAM repository |
| Snapshot version | **CTAM 0.7.2** (`Cargo.toml` `version`, also reported as `ctam_version` by `GET /status`) |
| Last refreshed | 2026-08-05 |

## What is adapted locally

Upstream pages link to CTAM design notes that live outside `doc/api/`
(`../CXOR.md`, `../RESET.md`, `../RESIZE.md`, `../REWIND_BRANCH.md`, `../VISION.md`); those files
are not vendored here, so each link is repointed at the BNG-local page covering the same ground:

| Upstream target | Local target |
|---|---|
| `../CXOR.md` | [`../state-algebra.md`](../state-algebra.md) |
| `../REWIND_BRANCH.md` | [`../state-algebra.md`](../state-algebra.md), [`../orchestration/OUC-001-branch-rewinding/`](../orchestration/OUC-001-branch-rewinding/README.md) |
| `../RESET.md` | [`../orchestration/OUC-003-restart-reconciliation/`](../orchestration/OUC-003-restart-reconciliation/README.md) |
| `../RESIZE.md` | [`../orchestration/OUC-005-context-resize-and-stale-work/`](../orchestration/OUC-005-context-resize-and-stale-work/README.md) |
| `../VISION.md` | [`../README.md`](../README.md) |

`README.md` additionally carries the version banner and a pointer to this page.

The CTAM 0.5.0 implementation selects `context_size_difficulty` from `clone_from`'s
branch-owned `context_size` when present, falling back to the live machine size only for work
created from trunk (`src/server/rest/crypto.rs` and `mining.rs`). The upstream prose still says
"live" unconditionally in several places. The local copies of `02-auth-errors.md`,
`06-crypto.md`, `07-mining.md`, and `08-data-models.md` use the implemented selected-branch rule.
`03-admin.md` and `05-branch-operations.md` contain matching terminology clarifications for
branch-preserving resize and rewind-aware commit/runway planning. The local admin/data-model
pages also correct the stale "format 4 current" prose to match `STATE_FORMAT_VERSION = 5`.
`09-examples.md` includes the required 0.5.0 rewind context-size fields and plans against live
`rewind_usable_depth`.
`04-branches.md` clarifies that branch creation's optional body carries tip preconditions but
still cannot set a name, and its index includes the 0.5.0 release endpoints.
The selected-branch difficulty and tip-precondition explanations consistently distinguish
branch logical size from live trunk generation.

Three adaptations were added in the 0.7.0 refresh:

- **`08-data-models.md` gains a "Trunk identity: the cross-repo encoding" section.** Upstream
  documents `trunk_hash` as an opaque hex string; BNG does not treat it as opaque, because it
  **recomputes S0 in C++ and compares**. The tagged-hash construction, the exact preimage layout
  for S0/S1+/`branch_digest`, and the fixed vectors are reproduced from
  `ctam/src/state/identity.rs`, which stays the normative source. This is the one local section
  that is a hard correctness dependency rather than a clarification — if it drifts, two honest
  nodes disagree.
- **`format_version` corrected to 6, and to "only loadable version".** Upstream prose still says
  "4 is current, 0–3 are legacy and still load" against a code constant of 6; and 0.7.0 *deleted*
  the v1–v5 read paths, so "legacy still load" is now false in both halves.
- **The `trunk_hash` type spec is a string, not a number.** Upstream renamed the field in the
  "Integer Types" list but left `Range: 0 to 2^64 - 1` / `JSON representation: decimal number`
  under it. The local copy splits key fields (still `u64`, and still restarting) from identity
  fields (hex string, never repeating).

A fourth local adaptation applies across `03-admin.md` and `08-data-models.md`:

- **BNG's reset size is stated where reset behaviour is described.** BNG resets the CTAM server at
  context size 27 and at no other size, so for BNG the reset origin is always `network_s0_hash`.
  Upstream necessarily documents the general case, since the endpoint accepts any size; the local
  copies name the BNG convention and mark the other sizes as what they are — a machine-level
  affordance for CTAM's own tests. Behaviour is unchanged, so this is a framing clarification.

The 0.7.1 refresh carried one upstream change and no new local adaptations:

- **`/status` gained `network_s0_hash`**, and the two identities are now documented apart.
  `03-admin.md` carries the field and a new "Network identity handshake" section; `08-data-models.md`
  renames its "S0 — the initial state" section to "S0 — the network identity" and adds "The reset
  origin", the same preimage evaluated at the live `context_size`. The preimage, the domain tag and
  the existing fixed vectors are **unchanged** — only which `context_size` goes into S0, which is
  now the pinned floor. The two shipped-blob network identities were added to the fixed-vector
  table, since those are the values BNG actually compares at handshake.

  Upstream renamed `Machine::initial_trunk_hash` to `reset_trunk_hash` in the same release. The
  vendored pages describe the behaviour, not the symbol, so only the "derived live, not frozen at
  reset" paragraph needed rewriting — it was arguing for the 0.7.0 semantics.

The 0.7.2 refresh carried the upstream `S0`-rewind change and two local additions:

- **`04-branches.md` closes its new "Rewinding to `S0`" section with a pointer to
  [`spec/08-genesis-and-height-zero.md`](../../bng/gip/GIP-0003-dual-mining-difficulty/spec/08-genesis-and-height-zero.md).**
  Upstream states the capability; the BNG-local line says which BNG requirement it discharges,
  since undoing the genesis commit is the only reason BNG asks for this target.
- **`09-examples.md` walkthrough 2 gains the `S0` step**, and its runway-planning `jq` selects
  `rewind_can_reach_s0`. Upstream changed only the version string on that page, but an example set
  that reads `rewind_oldest_height` alone now cannot tell an empty runway from an `S0` floor.

## Refreshing

```bash
cp <ctam>/doc/api/*.md doc/ctam/api/
# re-apply the banner, local links, and code-verified clarifications listed above
diff -rq <ctam>/doc/api doc/ctam/api
```

Then reconcile the **surrounding** BNG pages, which are written here and do go stale:

- [`../README.md`](../README.md) — the client call surface table and the commit/rewind semantics
- [`../ctam-branches-vs-trunk.md`](../ctam-branches-vs-trunk.md) — the branch lifecycle table
- [`../orchestration/`](../orchestration/README.md) — any use case whose status was "blocked on"
  a daemon capability that has since shipped
- [`../integration.md`](../integration.md) — what the C++ client actually calls today

A route that appears or disappears upstream is the signal that one of those needs work.
The 0.4.0 → 0.5.0 refresh added replacement-tip reorg commits, branch release, tip
preconditions, mixed-context-size rewind, branch-owned context size, stable problem codes, and
live runway/backing observability. Those changes remove several daemon-side blockers from the
disconnect, reorg, resize, and stale-work orchestrations.

The 0.5.0 → 0.6.0 refresh added no routes and no DTO fields. Two behaviour changes landed:

- **`0.5.1`** — proof-of-work digests are compared **little-endian**, matching Bitcoin Core's
  `UintToArith256`. `06-crypto.md`, `07-mining.md`, and `08-data-models.md` carry the rule and
  the corrected `digest_hex` examples (significant end on the **right**). This was a coupled
  release: BNG's verifier carried the same big-endian bug and was fixed in lockstep, so a `0.5.0`
  daemon and a fixed node do not interoperate. Any chain mined under the old rule is invalid.
- **`0.6.0`** — `rewind_history_depth` defaults to **288** (Core's `MIN_BLOCKS_TO_KEEP`, two days
  at a 10-minute target) instead of 16, and a `--rewind-history-depth` CLI flag overrides the
  config key. `01-overview.md` and `05-branch-operations.md` carry both. Roughly +0.5 GiB RSS per
  daemon at `ctx_size 27`; BNG's regtest bootstrap pins the flag back to 16.

Neither change alters the client call surface, so `../integration.md` and the orchestration pages
needed no route work — but callers must still plan against `rewind_usable_depth` from
`GET /status`, never against the configured depth, which the raised default does not change.

The 0.6.0 → 0.7.0 refresh added no routes either, but it is the first **coupled** refresh since
`0.5.1`, and it is coupled on both the wire *and* on disk (CTAM-0008):

- `trunk_key: u64` → `trunk_hash`, a chained 32-byte value rendered as 64-char lowercase hex, on
  `GET /status`, `POST /admin/reset`, `GET`/`POST /admin/state`, `POST /admin/state/load`,
  `POST /branches` and `GET /branches/{key}`. The branch DTO field `parent_key` is now
  `parent_trunk_hash`.
- **`GET /status` gains `seed_empty_trunk`** (boolean, `always_preseed_random_state` in the
  server's `config.toml`). It exists so BNG can recompute S0; it is not decorative.
- `STATE_FORMAT_VERSION` 5 → 6, pre-v6 **refused outright** with the v1–v5 read paths deleted.
  Upgrading a deployment means stop the CTAM server, discard the state directory, replay.
- No `is_initial_state` field was added, deliberately: `trunk_hash == S0` already answers that
  question exactly, and a second answer could only ever disagree with the first.

**BNG-side consequences, which do not land automatically:** the C++ client DTOs
(`src/crypto/ctam_client.h`) must carry the hash rather than a `uint64_t`;
`IsCtamZeroBlockState` — which exists twice — becomes `CtamIsAtInitialState()`, a *computed*
comparison against S0 rather than a shape test; and the three-term cache match in
`ctam_miner.cpp` loses its `trunk_key` term. Tracked in
[`../../bng/gip/GIP-0003-dual-mining-difficulty/spec/09-trunk-hash-adoption.md`](../../bng/gip/GIP-0003-dual-mining-difficulty/spec/09-trunk-hash-adoption.md).

The 0.7.0 → 0.7.1 refresh adds one `GET /status` field, `network_s0_hash`, and no routes. It is
**not** coupled on disk — `STATE_FORMAT_VERSION` stays 6 — and a 0.7.1 server still answers a
0.7.0 client, which simply ignores the field. The reverse does not hold once the client requires
it: a node that treats the field as mandatory, as BNG's handshake does, rejects a 0.7.0 server as
a pre-handshake server.

- **`GET /status` gains `network_s0_hash`** — the four-input, floor-pinned network identity. The
  preimage and the `BNG/CTAM/TrunkS0/1` tag are unchanged from 0.7.0; what changed is that S0 is
  evaluated at the **floor** context size rather than the live one.
- **`trunk_hash`'s documented meaning narrows** to the trunk's position. `POST /admin/reset`
  installs the *reset origin* — the same preimage at the reset `context_size`. BNG resets at 27,
  so for BNG the origin is always `network_s0_hash`.
- The "no `is_initial_state` field" decision above stands, and is now cheaper to honour: the test
  is `trunk_hash == network_s0_hash`, read off one response with nothing recomputed.

**BNG-side consequences:** `ComputeCtamS0()` loses its `context_size` argument and becomes a
per-network constant derived from `chainparams` alone; `CtamStatusIsAtInitialState()` stops
recomputing and compares the two reported hashes; and a new startup handshake compares the
server's `network_s0_hash` against the locally derived one before anything else touches the
server. Tracked in
[`../../bng/gip/GIP-0003-dual-mining-difficulty/spec/10-ctam-server-handshake.md`](../../bng/gip/GIP-0003-dual-mining-difficulty/spec/10-ctam-server-handshake.md).

The 0.7.1 → 0.7.2 refresh adds one `GET /status` field, `rewind_can_reach_s0`, and no routes. It
is **additive on the wire and unchanged on disk** — `STATE_FORMAT_VERSION` stays 6, so a 0.7.1
state directory loads — and a client that never sends a null rewind target sees identical
behaviour apart from a larger `rewind_usable_depth`.

- **`S0` is a rewind target.** `POST /branches/{key}/rewind` accepts **null** `back_to_height` and
  `back_to_block_hash` together, which names the reset state preceding the first committed block.
  One field without the other is `422`; a fabricated height-0 checkpoint is still `409`; `S0` is
  reachable only by the null form. `num_of_commits`, if sent, must equal the whole retained depth,
  and `back_to_context_size` is still asserted. Committing that branch untouched is an ordinary
  pure pop: same trunk bits, same context seed, the recorded reset `trunk_hash` restored,
  `bng_*` back to null, journal consumed. It is not a reset — a reset *discards* the journal,
  this *consumes* it as the undo record it always was.
- **The first commit after a reset counts as usable runway.** Its journal entry has no parent
  checkpoint because its parent is a state rather than a block; the runway walk and pop-mode commit
  used to read that absence as "nothing to rewind to". `rewind_usable_depth` is therefore one
  larger wherever that operand is retained, and the vendored `rewind_usable_depth` prose no longer
  says the operand is retained-but-unusable.
- **`rewind_oldest_height` is null for two different reasons now** — an empty runway, or a runway
  whose floor is `S0` — and `rewind_can_reach_s0` is the field that separates them. It describes
  where the runway ends, not where the machine is: on arrival at `S0` the journal is consumed, so
  it reads `false` there. It is advisory; every rewind is validated against the journal anyway.

**BNG-side consequences, none of which land automatically:** `CtamRestClient::Rewind()` and
`RewindBranch()` must be able to *send* the null target (an omitted field is not the same wire
value as an explicit null, and the pure-pop-to-`S0` call is the one that needs it); the client's
status DTO should carry `rewind_can_reach_s0` rather than inferring an `S0` floor from a null
`rewind_oldest_height`; and `EnsureCtamAlignedTo()`'s "rewind vs. reset + replay" choice may now
reach `S0` by rewind where it previously had to reset. What the node does today is written
against 0.7.1 and is **unverified against 0.7.2** — the functional and unit suites have to be
re-run from scratch before any claim here is treated as established. Requirement side:
[`../../bng/gip/GIP-0003-dual-mining-difficulty/spec/08-genesis-and-height-zero.md`](../../bng/gip/GIP-0003-dual-mining-difficulty/spec/08-genesis-and-height-zero.md).

## Checking a live daemon against this snapshot

```bash
curl -s http://127.0.0.1:8080/status | jq .ctam_version    # must read "0.7.2"
curl -s http://127.0.0.1:8080/status | jq '.trunk_hash, .seed_empty_trunk, .network_s0_hash, .rewind_can_reach_s0'
# trunk_hash: 64-char lowercase hex, never a number. seed_empty_trunk and network_s0_hash must
# both be present — the first is an S0 input, the second is the handshake value, and a server
# missing either is pre-0.7.1. A missing rewind_can_reach_s0 means a pre-0.7.2 server, on which
# the first commit after a reset cannot be rewound and S0 is reachable only by admin/reset.
```

The daemon also serves its own hand-written OpenAPI spec at `/api/v1/openapi.json` when
`[rest.docs]` is enabled. That spec is maintained separately from these pages upstream, so where
the two disagree, neither is automatically right — check the router.
