# API snapshot provenance

The nine numbered pages plus `README.md` in this folder start from the CTAM server's own API
reference. Local changes are limited to the version banner, links to vendored BNG material, and
the code-verified clarifications listed below.

| | |
|---|---|
| Upstream tree | `ctam/doc/api/` in the CTAM repository |
| Snapshot version | **CTAM 0.7.0** (`Cargo.toml` `version`, also reported as `ctam_version` by `GET /status`) |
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
  documents `trunk_hash` as an opaque hex string; BNG does not treat it as opaque, because
  `IsCtamInitialState()` **recomputes S0 in C++ and compares**. The tagged-hash construction, the
  exact preimage layout for S0/S1+/`branch_digest`, and the fixed vectors are reproduced from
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
`IsCtamZeroBlockState` — which exists twice — becomes `IsCtamInitialState()`, a *computed*
comparison against S0 rather than a shape test; and the three-term cache match in
`ctam_miner.cpp` loses its `trunk_key` term. Tracked in
[`../../bng/gip/GIP-0003-dual-mining-difficulty/spec/09-trunk-hash-adoption.md`](../../bng/gip/GIP-0003-dual-mining-difficulty/spec/09-trunk-hash-adoption.md).

## Checking a live daemon against this snapshot

```bash
curl -s http://127.0.0.1:8080/status | jq .ctam_version    # must read "0.7.0"
curl -s http://127.0.0.1:8080/status | jq '.trunk_hash, .seed_empty_trunk'
# trunk_hash: 64-char lowercase hex, never a number. seed_empty_trunk must be present —
# its absence means a pre-0.7.0 server, against which S0 cannot be computed.
```

The daemon also serves its own hand-written OpenAPI spec at `/api/v1/openapi.json` when
`[rest.docs]` is enabled. That spec is maintained separately from these pages upstream, so where
the two disagree, neither is automatically right — check the router.
