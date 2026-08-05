# 09 — Adopting CTAM's `trunk_hash`

**What this is:** the BNG-side implementation plan for CTAM-0008, which shipped in CTAM 0.7.0.
It is a list of edits, in dependency order, each with its own acceptance test.

**What it is not:** a re-argument of the design. That is settled upstream at
`ctam/doc/proposals/CTAM-0008-trunk-hash-identity/`, and its consequences for this GIP's model are
worked through in
[`08-genesis-and-height-zero.md` §1.2](08-genesis-and-height-zero.md#12-the-two-hashes-and-what-each-answers).
Read that first; this document assumes it.

**Sequencing note.** Committing genesis
([`08-genesis-and-height-zero.md` §4](08-genesis-and-height-zero.md#4-genesis-is-committed-the-s0-to-s1-transition))
is a *different* change, and it is the larger one. This plan landed first and did not depend on
it. Every step below was valid whether or not genesis was committed; where a step looks different
now that it is, that is said in place.

**One thing this plan got wrong, corrected in place below.** It specified S0 over the **live**
`context_size`. That is not an identity: GIP-0003 retargets the memory dial, so the value would
follow chain state and the handshake would pass at startup and begin failing at the first memory
retarget. What shipped pins the **floor** size and splits the value in two — `network_s0_hash`
(which network?) and `trunk_hash` (where is the trunk?).
[`10-ctam-server-handshake.md`](10-ctam-server-handshake.md) owns that contract and is normative
where this document and it disagree.

---

## 0. The one-paragraph summary

`trunk_key: uint64_t` becomes `trunk_hash`, a 32-byte value that arrives as 64-char lowercase hex.
BNG gains the ability to **compute** one specific value of it — S0, the initial trunk state — from
chain parameters **alone**, before it has spoken to any server. Three things follow: a shape test
becomes an equality test, a three-term cache match becomes a one-term match, and a class of silent
seed-divergence becomes a startup error. Nothing about block identity changes.

---

## 1. Prerequisites and blast radius

### 1.1 This is a coupled upgrade

A 0.7.0 CTAM server does not interoperate with a node built against 0.6.0, in either direction:
the wire field is renamed and retyped. There is no version-negotiation path and none should be
added — `ctam_version` on `/status` is for diagnostics, not for branching behaviour.

Consequences that must be handled in the same change, not deferred:

| Thing | Action |
|---|---|
| `test/ctam/ctam_server_bootstrap.py` | must build/locate a **0.7.0** server binary |
| Any cached CTAM state directory | must be deleted — `STATE_FORMAT_VERSION` 6 refuses pre-v6 outright |
| Cached functional datadirs holding CTAM state | same |
| C++ unit-test JSON fixtures | ~10 hand-written `/status` blobs in `src/test/bng/ctam_miner_tests.cpp` still say `"trunk_key":0` and `"ctam_version":"0.6.0"` |
| Python fixtures asserting `trunk_key` | `test/functional/interface_ctam_rest_mining.py:230,286` |

**Block ids do not change.** `trunk_hash` is metadata about trunk mutations; it is not an input to
CTA-SHA256. Replaying the same blocks yields the same trunk states and the same digests. Genesis
constants in `chainparams.cpp` are untouched by this change. (Committing genesis is the change
that re-mines them — see the genesis document §4.1.)

Verified against the CTAM tree rather than assumed: `trunk_hash` occurs in `src/state/` and
`src/server/rest/` only, never in `src/crypto/`, and `BranchState::cxor` takes the trunk's bits
(`&TrunkState`) rather than its identity.

### 1.2 The state-directory reset was an opportunity, and it was taken

Every deployment had to discard its CTAM state directory and replay anyway, so landing
[genesis's commit](08-genesis-and-height-zero.md#4-genesis-is-committed-the-s0-to-s1-transition)
in the same cycle paid for one rebuild instead of two. Both are in the same branch.

---

## 2. Step 1 — the wire type

**Files:** [`src/crypto/ctam_client.h`](../../../../../src/crypto/ctam_client.h),
[`src/crypto/ctam_client.cpp`](../../../../../src/crypto/ctam_client.cpp)

### 2.1 Introduce the type

```cpp
//! A CTAM trunk identity (CTAM-0008). 32 bytes, carried on the wire as 64
//! lowercase hex characters. Chains on every commit and never repeats, so
//! equality is a sound generation check. BNG can compute exactly one value of
//! it -- S0, the initial state -- and must never attempt to derive any other.
using CtamTrunkHash = std::array<unsigned char, 32>;
```

`uint256` is the tempting alternative and it is the wrong one. `uint256` carries Bitcoin's
byte-order conventions — `ToString()` reverses, `FromHex()` reverses — and CTAM's hex is plain
big-endian-order bytes, first byte first. Reusing `uint256` puts a reversal exactly where the
[settled byte-order bug](../analysis/) used to live. A distinct type with its own hex helpers makes
the reversal impossible to write by accident.

### 2.2 Replace the fields

Six DTOs carry it. All are plain renames plus a retype:

| Struct | Field | Becomes |
|---|---|---|
| `StatusResult` | `uint64_t trunk_key` | `CtamTrunkHash trunk_hash` |
| `StatusResult` | *(new)* | `bool seed_empty_trunk` |
| `ResetResult` | `uint64_t trunk_key` | `CtamTrunkHash trunk_hash` |
| `BranchInfo` | `uint64_t parent_key` | `CtamTrunkHash parent_trunk_hash` |
| `SaveStateResult` | `uint64_t trunk_key` | `CtamTrunkHash trunk_hash` |
| `StateInfoResult` | `std::optional<uint64_t> trunk_key` | `std::optional<CtamTrunkHash> trunk_hash` |
| `LoadStateResult` | `uint64_t trunk_key` | `CtamTrunkHash trunk_hash` |

Parsing: a `RequireJSONTrunkHash(response, key, endpoint)` helper alongside the existing
`RequireJSONUInt64`/`RequireJSONString`, rejecting anything that is not exactly 64 hex characters.
**Reject uppercase on read?** No — accept it, normalise to lowercase bytes. CTAM's own `from_hex`
accepts either case, and a strict reader here would be a gratuitous second opinion. But always
*emit* lowercase.

`seed_empty_trunk` is a `bool` and is **required**, not optional. Its absence means a pre-0.7.0
server, which is an error, and one worth reporting in those words rather than as a missing-field
parse failure.

### 2.3 Acceptance

- ✅ `ctam_miner_tests.cpp` round-trips status/reset/save/load/branch blobs and compares each hash
  against a literal.
- ⬜ A `/status` blob missing `seed_empty_trunk` produces an error naming the server version
  requirement, not a generic parse error. **The error message is written
  (`RequireJSONTrunkHash` in `ctam_client.cpp`) but is not yet pinned by a test.** The Python side
  *is* covered, by the version gate in `ctam_server_bootstrap.py`, which is where a stale binary
  actually gets picked up — `cargo build` reuses whatever is in `target/release`.

---

## 3. Step 2 — computing S0

**Files:** new `src/crypto/ctam_trunk_identity.{h,cpp}`;
[`src/kernel/chainparams.cpp`](../../../../../src/kernel/chainparams.cpp)

### 3.1 The primitive

```cpp
//! BIP-340 tagged hash: SHA256(SHA256(tag) || SHA256(tag) || msg).
CtamTrunkHash CtamTaggedHash(std::string_view tag, Span<const unsigned char> msg);

//! S0 -- the identity of a trunk with no commits since its last reset.
//!
//!   TaggedHash("BNG/CTAM/TrunkS0/1",
//!              context_size:u64le || blob_sha256[32] || seed_empty_trunk:u8)
//!
//! Every field is fixed-width little-endian. See
//! doc/ctam/api/08-data-models.md, "Trunk identity: the cross-repo encoding".
CtamTrunkHash ComputeCtamS0(std::string_view tag,
                            uint32_t context_size,
                            const CtamTrunkHash& resize_seed_blob_sha256,
                            bool seed_empty_trunk);
```

Note `context_size` is a `u64` **in the preimage** even though BNG carries it as `uint32_t`. Widen
at the encode step; do not change the field type.

**The tag is a parameter, not a literal**, and it comes from `Consensus::Params` (§3.2). It carries
a version — CTAM bumps `/1` → `/2` if the encoding changes — and an encoding change is precisely
the event that must not be able to make two nodes silently agree. A hardcoded tag would make that
migration a code change moving every network at once; a chain parameter makes it a per-network
answer.

Core already has a BIP-340 tagged hash (`CHashWriter`/`HashWriter` with `SHA256Uint256`), but its
tag handling and its `uint256` output both fight this encoding. A ~20-line local implementation
over `CSHA256` is clearer than adapting one, and it can carry the fixed vectors as its own tests.

### 3.2 Pin the seed blob in chain parameters

**This is the part with real security content and it does not exist today.**
`resize_seed_blob_sha256` is parsed off `/status`
([`ctam_client.cpp:382`](../../../../../src/crypto/ctam_client.cpp)) and **never compared against
anything**. A node currently accepts whatever blob its CTAM server happens to hold. Two nodes with
different blobs derive different block ids from the same headers, and nothing says so until the
chains fail to agree.

Add to `Consensus::Params` — the tag included, so that S0 is wholly a function of chain parameters
plus the live `context_size` (which cannot be pinned, since the trunk is resizable and S0 is
defined for whatever size it currently holds):

```cpp
//! SHA-256 of the CTAM resize seed blob this network's block identities are
//! derived from. A CTAM server reporting a different digest is not this
//! network's server, whatever its chain says.
uint256 ctamResizeSeedBlobSha256;
//! Whether a fresh trunk is filled from that blob (true) or zeroed (false);
//! `always_preseed_random_state` on the server. An S0 input, so it is a
//! consensus parameter here rather than an operator preference.
bool ctam_seed_empty_trunk;
//! Domain-separation tag for the S0 tagged hash. Here rather than hardcoded
//! because it carries a version; see above.
std::string ctam_trunk_s0_tag{"BNG/CTAM/TrunkS0/1"};
```

**Store the digest as lowercase hex, not `uint256`.** `uint256`'s string constructor and
`ToString()` both reverse, because Bitcoin displays hashes big-endian; CTAM's hex is plain
first-byte-first, and this value is compared against the string `/status` returns. A `uint256` here
reverses it, the comparison fails, and nothing in the error says why.

Values for mainnet/testnet/regtest come from the blob each network is mined against. The digest in
the existing unit-test fixtures — `b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1` —
is the one the current test blob produces; **confirm it against the shipped `minrndseed.blob`
before pinning it**, because the fixtures were written by hand and have never been checked against
a running server.

**Answered, by observation.** `always_preseed_random_state` defaults to `false` in the server's
code and is set `true` in the shipped `config.toml`, so reading the config file would have given
the wrong answer and made the S0 comparison reject every correctly-configured node. A 0.7.0 server
was built and started the way `ctam_server_bootstrap.py` starts one — **no `--config`** — and asked:

```
$ curl -s http://127.0.0.1:PORT/status | jq '.trunk_hash, .seed_empty_trunk, .resize_seed_blob_sha256'
"c5a1b4c390b9a2a4ea261c1f77e236fea035c7cb5ac5cd57323891fb84dc0ad9"
false
"b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1"
```

So **`seed_empty_trunk = false`**, and the blob digest is the shipped `minrndseed.blob`
(`shasum -a 256` agrees, and it is the value the pre-existing unit-test fixtures already carried).
`ComputeCtamS0("BNG/CTAM/TrunkS0/1", 27, b3f09ab7…, false)` reproduces `c5a1b4c3…` exactly, so this
is pinned against a live server rather than against a config file.

A deployment that *does* start CTAM with the shipped `config.toml` is therefore **not** running
this network's server, and now says so at startup instead of deriving different block ids in
silence. That is the whole point of the check, and it is worth knowing it fires on a plausible
one-line misconfiguration rather than an exotic one.

### 3.3 Acceptance

- Unit test reproduces both S0 fixed vectors from CTAM-0008 §9
  (`6b0b2e81…` for the flag false, `4454e501…` for true, at `context_size 27` with an all-zero
  blob digest). These are the cross-repo contract; if they fail, nothing downstream is meaningful.
- A test that flipping `seed_empty_trunk` changes the result, so the input cannot be dropped by a
  later "simplification". Likewise for the tag, the context size and the blob.
- A test that the hex is **not** reversed, pinned with an asymmetric value so a `uint256`-style
  reversal cannot pass.
- A test that every network's pinned digest parses, so a bad constant fails in the suite rather
  than at a node's startup.

**Landed** as `src/test/bng/ctam_trunk_identity_tests.cpp` (7 cases), including the live-server
vector above.

---

## 4. Step 3 — `CtamIsAtInitialState()`

**Files:** new shared declaration in [`src/node/ctam_sync.h`](../../../../../src/node/ctam_sync.h)
(or a new `ctam_trunk_state.h`); callers in
[`ctam_sync.cpp`](../../../../../src/node/ctam_sync.cpp) and
[`ctam_miner.cpp`](../../../../../src/node/ctam_miner.cpp)

### 4.1 One definition

```cpp
//! True iff CTAM's trunk is at S0 -- the initial state, with no commits since
//! its last reset.
//!
//! This is an equality against a locally computed value, not a shape test. It
//! therefore also proves that the context size, the seed blob and the
//! blob-vs-zeros fill all match this network's parameters: they are S0 inputs.
//!
//! It never infers the answer from height -- S0 has none. It does assert the
//! checkpoint metadata is absent, which is an invariant *given* S0, not
//! evidence *for* it. And it says nothing about *history*: a reset at the same
//! context size reproduces the same S0, so this answers "nothing committed
//! since the last reset", never "nothing ever committed".
bool CtamIsAtInitialState(const CtamRestClient::StatusResult& status,
                        const Consensus::Params& params);
```

**One subtlety the existing unit tests caught, worth stating before someone
"simplifies" it away.** The predicate must *also* assert that `bng_height` and
`bng_block_hash` are absent. That is not the old substitution returning: the
identity is established first, by the hash, and the absent metadata is a
consistency check on top of it. A trunk at S0 has had no block hashed into it, a
reset clears the metadata, and every commit moves the identity off S0 -- so no
CTAM server can report both, and one that does is self-contradictory. Inferring
S0 *from* missing height is the bug; requiring missing height *given* S0 is an
invariant, and refusing the contradiction is fail-closed.
`mining_preflight_rejects_stale_ctam_trunk_without_starting_job` and
`verify_header_rejects_stale_ctam_trunk_without_hashing` both fail without it.

`IsCtamZeroBlockState` currently exists **twice**, independently, with no shared header
([`ctam_sync.cpp:80`](../../../../../src/node/ctam_sync.cpp),
[`ctam_miner.cpp:42`](../../../../../src/node/ctam_miner.cpp)). Two copies of a shape test was
already bad; two copies of an encoding comparison is worse, because they can disagree about the
*preimage* rather than merely about the shape. **One definition, in a header. This is not
optional.**

### 4.2 Call-site conversions

| # | Site | Change |
|---|---|---|
| 1 | `ctam_sync.cpp:80` | delete — becomes the shared definition |
| 2 | `ctam_miner.cpp:42` | delete the duplicate |
| 3 | `ctam_miner.cpp:58` `RequireCtamTrunkState` | `expected_height == 0 && CtamIsAtInitialState(...)`. The `expected_height == 0` half **stays** and stays wrong; it is §7's to remove, not this change's. Leave a comment saying so, pointing at the genesis document. |
| 5 | `ctam_sync.cpp:94` `matches_target` | same shape, same caveat |
| 6 | `ctam_sync.cpp:222-225` import base | `trunk_is_usable = CtamIsAtInitialState(status, params)`. This one **gains** a real check: today it reads `status.trunk_key == 0` inside a branch already guarded by absent height/hash, i.e. it checks nothing. |
| 11 | `ctam_miner.cpp:251-253` `canonical_zero` | collapses to `CtamIsAtInitialState(original, params)`. Delete the separate `original.context_size == difficulty.major_ctam_difficulty_context_size` term — **only after** confirming the difficulty's context size is what S0 is computed at; if the self-check can run at a non-default size, pass that size explicitly rather than trusting `status.context_size`. |
| — | `ctam_miner.cpp:287-289` reset postcondition | `reset.trunk_key != 0` becomes `reset.trunk_hash != ComputeCtamS0(...)`. A reset that does not land on S0 is now detectable rather than assumed. |
| — | `ctam_sync.cpp:1075` (client-side) | the `status.trunk_key != 0 \|\| ...` guard follows the same rewrite |

Sites 4, 7, 8, 9, 10 and 12 in the genesis document's §5 table encode the *height* convention, not
the identity one. They are untouched here. Do not "tidy" them in passing — they are §7's evidence.

### 4.3 Acceptance

- Unit test: a `/status` blob at S0 for the params' context size returns true; the same blob with a
  different `resize_seed_blob_sha256` returns **false** (this is the seed-divergence case, and it
  is the one the old code could not see); the same blob with a different `context_size` returns
  false; the same blob with `seed_empty_trunk` flipped returns false.
- Unit test: a blob with a committed `trunk_hash` and null height/hash returns false. Under the old
  predicate this shape read as the zero state.

---

## 5. Step 4 — collapse the three-term cache match

**File:** [`src/node/ctam_miner.cpp:560-575`](../../../../../src/node/ctam_miner.cpp)

Today:

```cpp
// Branch keys restart after every registry clear, and trunk_key is therefore
// not a chain identity. Match the complete observed checkpoint before trusting
// a retained lineage; [...]
if (it->second.trunk_key == status.trunk_key &&
    it->second.trunk_height == status.bng_height &&
    it->second.trunk_block_hash == status.bng_block_hash) {
```

The comment's premise is now false: `trunk_hash` **is** a state identity and never repeats. The
match becomes one term, and `RetainedVerificationBranch` drops `trunk_height` and
`trunk_block_hash`.

**Do this as its own commit**, after step 3 has landed and is green. It is the one step that
changes a *decision* rather than a representation: if the identity is wrong, a stale lineage gets
trusted, and the failure is a wrong verification result rather than a parse error. Isolating it
means a bisect lands on it directly.

Two things to check while there, both cheap:

- `GetBranch()` is called immediately afterwards to confirm the branch is not orphaned. With
  `parent_trunk_hash` on the DTO, that call can compare `branch_info.parent_trunk_hash ==
  status.trunk_hash` directly, which is what `orphan` means. Prefer the explicit comparison and
  keep reading `orphan` as the server's own opinion — CTAM-0008 §8 recommends keeping the flag.
- `g_ctam_tip_generation` (`ctam_miner.cpp:~70`) is a local counter serving the same purpose the
  now-retired `trunk_revision` served upstream. Check whether it is still load-bearing. **Do not
  delete it in this change** — CTAM-0008 §8 makes exactly that point about its own counter and
  gives it its own change with its own tests.

---

## 6. Step 5 — close the fail-open fork at S0

**File:** [`src/node/ctam_miner.cpp:649-651`](../../../../../src/node/ctam_miner.cpp)

The `parent_is_zero_state` path creates its branch with a bare `CreateBranch()`, where every other
path passes `(*status.bng_height, *status.bng_block_hash)` as a tip precondition. It is the one
path with nothing to pair against, so it is the one path that fails **open** if the trunk moves
under it ([`08-genesis-and-height-zero.md` §6.1 defect 2](08-genesis-and-height-zero.md)).

`POST /branches` still accepts only a height/hash precondition, so the check cannot be made
*before* the fork. But `GET /branches/{key}` now returns `parent_trunk_hash`, so it can be made
after:

```cpp
const uint64_t branch_key{client.CreateBranch()};
const auto info{client.GetBranch(branch_key)};
if (info.parent_trunk_hash != expected_s0) {
    // The trunk moved between the status read and the fork. Typed, fail-closed,
    // and indistinguishable to the caller from any other tip-mismatch.
    throw VerificationStateError("CTAM trunk moved while forking from the initial state");
}
```

One extra round trip on a path taken once per genesis-parented header. Do not skip it on the
grounds of cost without measuring — see [`CLAUDE.md`](../../../../../CLAUDE.md).

This step is **deleted wholesale** if §7 lands, because the path itself goes away. Land it anyway:
§7 is not scheduled, and an open failure on a consensus path should not wait on an unscheduled
change.

---

## 7. Step 6 — the startup self-check gets cheaper

**File:** [`src/node/ctam_miner.cpp:236-310`](../../../../../src/node/ctam_miner.cpp)
(`GetGenesisPowHash`)

Today the self-check runs save → `AdminReset` → derive → `AdminLoadState` unless `canonical_zero`
holds. With `CtamIsAtInitialState()` that condition is now *exactly* right rather than approximately
right, so the fast path can be taken with confidence in the case that matters most — a fresh
datadir, which is every functional test run.

Concretely: the `canonical_zero` computation becomes the shared predicate (step 3, site 11), and
the save/reset/load dance stays for the case where it is genuinely needed. No structural change,
one predicate swap — but it converts "we think this is the initial state" into "this is the initial
state", on the path that decides whether the node will accept the network's genesis at all.

The two larger options — compare a *committed* genesis id instead of re-deriving, or drop the dance
entirely — both depend on §7 and are not in scope here.

---

## 8. Step 7 — fixtures, harness, and the Python side

| File | Change |
|---|---|
| `src/test/bng/ctam_miner_tests.cpp` | ~10 `/status` JSON blobs: `"trunk_key":0` → `"trunk_hash":"<64 hex>"`, add `"seed_empty_trunk"`, bump `"ctam_version"` to `0.7.0`. **Use a real computed S0 for the initial-state blobs**, not a placeholder — a fixture that is not S0 makes every `CtamIsAtInitialState()` assertion vacuous. |
| `src/test/bng/ctam_miner_tests.cpp:483-484` | `"parent_key":N` → `"parent_trunk_hash":"<hex>"` |
| `src/test/bng/ctam_miner_tests.cpp:625-633` | `/admin/state`, `save`, `load`, `reset` blobs; `"format_version":5` → `6` |
| `src/test/bng/ctam_rest_client_tests.cpp:107,133,142` | assertions comparing `trunk_key` to a branch key — `trunk_hash` is no longer derived from the branch key, so these become "changed"/"unchanged" assertions rather than equality-with-key |
| `src/test/util/setup_common.cpp:111` | `reset.trunk_key != 0` → S0 comparison |
| `test/functional/interface_ctam_rest_mining.py:230` | `assert_equal(status["trunk_key"], 0)` → assert `trunk_hash` equals computed S0 |
| `test/functional/interface_ctam_rest_mining.py:286` | `assert_equal(committed_status["trunk_key"], winning_branch)` → **assert it differs from the pre-commit hash.** The old assertion encoded "trunk_key becomes the committed branch key", which is no longer how the identity is produced. |
| `test/ctam/ctam_server_bootstrap.py` | require a 0.7.0 binary; delete stale state dirs |
| `test/functional/test_framework/ctam_block_solver.py` | see the test re-audit document |

A Python `compute_ctam_s0(context_size, blob_sha256_hex, seed_empty_trunk)` helper belongs in the
functional framework — ~10 lines with `hashlib` — so Python-side assertions are derived rather than
pasted. Pin it with the same two fixed vectors.

---

## 9. Order, and what each step buys

| # | Step | Depends on | Buys |
|---|---|---|---|
| 1 | Wire type (§2) | — | the node talks to a 0.7.0 server at all |
| 2 | `ComputeCtamS0` + chainparams (§3) | 1 | seed divergence becomes detectable |
| 3 | `CtamIsAtInitialState()` (§4) | 2 | one definition; context size and blob checked everywhere |
| 4 | Cache match (§5) | 3 | removes a term that was never an identity |
| 5 | Fail-closed fork (§6) | 3 | closes the one open-failing verification path |
| 6 | Self-check (§7) | 3 | the fast path is now provably correct |
| 7 | Fixtures (§8) | 1–6 | the suite means what it says |

Steps 1–3 are one landing: the tree does not build between them. Steps 4, 5 and 6 are separately
bisectable and should be separate commits. Step 7 tracks whichever step touches its file.

---

## 10. What this plan deliberately does not do

Named so they are not mistaken for oversights.

- **Commit genesis.** [`08-genesis-and-height-zero.md` §7](08-genesis-and-height-zero.md#7-the-fix-commit-genesis).
  Separate change, larger, needs a chain rebuild.
- **Delete `g_ctam_tip_generation`.** §5 above; wants its own tests.
- **Make branch keys hashes.** ~163 BNG sites, its own proposal (CTAM-0008 §7.2/§8).
- **Name rewind targets by `trunk_hash`.** Impossible by construction: BNG cannot derive S1+.
  Rewind lineage stays `(height, block_hash)` and should be expected to stay there permanently.
- **Add an `is_initial_state` field to `/status`.** Upstream declined it deliberately; a second
  answer to a question that already has an exact one can only ever disagree with it.
- **Persist `trunk_hash` in BNG's own datadir.** Nothing needs it across restarts today. If
  something later does, that is a format change with its own migration question.

---

## 11. What landed, and what is still open

Recorded here rather than left implicit, so the plan is readable as a status.

**Landed**

| Step | State |
|---|---|
| §2 wire type + DTO retypes + `RequireJSONTrunkHash` | done |
| §3 `ComputeCtamS0`, `crypto/ctam_trunk_identity.{h,cpp}` | done, 7-case suite, both cross-repo vectors |
| §3.2 chainparams pin (all five networks) + the S0 domain tag | done, values taken from a live 0.7.0 server |
| §4 one `CtamIsAtInitialState()` behind a header; both copies deleted | done |
| §5 three-term cache match collapsed to one | done |
| §6 fail-closed fork at S0 | done, with a test that the trunk moving is a cannot-tell |
| §7 self-check predicate swap | done (via §4 site 11) |
| §8 C++ fixtures, `setup_common`, four Python tests, harness version gate | done |
| Python `compute_ctam_s0` + `ctam_trunk_hash()` / `assert_ctam_initial_state()` | done |

C++ suite: **160/160**, one suite more than before this change.

**Open, and deliberately so**

- The missing-`seed_empty_trunk` parse error is unpinned (§2.3).
- **Whether a reindex reproduces the same trunk *state* is still unverified, and `trunk_hash`
  cannot verify it.** The obvious check was written, run, and refuted its own premise: a rebuild
  batches its commits (30 blocks in 8 commits, per the node's own log) while a normal sync commits
  once per block, and `trunk_hash` chains **per commit** over a digest of that commit's delta. The
  identity therefore differs by design for the same chain. What is now pinned by
  [`ctam_reindex_state_identity.py`](../../../../../test/functional/ctam_reindex_state_identity.py)
  is that every block id survives a reindex, plus the cadence difference itself. Closing the
  remaining gap would need a digest of the trunk bits, which CTAM declines to expose on cost
  grounds. See [`../tests/trunk-hash-test-reaudit.md`](../tests/trunk-hash-test-reaudit.md) §2.1.
- **`trunk_hash` must never be compared across nodes**, or against a value recorded before a
  reindex. CTAM-0008's "cross-node agreement" holds only for equal commit cadence, and a reindexed
  node does not have it. `(height, block_hash)` remains the only cross-node identity.
- The fixture-regeneration guard (that document's §5.5) is not written. It is the item that turns
  "audit each regenerated fixture" into "cannot recur".
- Everything in §10.

## 12. Tracking

Open items for this plan live in [`../STATUS.md`](../STATUS.md) under the `X` (CTAM architecture)
prefix, per that file's rule that it is the only tracker. This document holds the *how*; STATUS
holds the *whether*.
