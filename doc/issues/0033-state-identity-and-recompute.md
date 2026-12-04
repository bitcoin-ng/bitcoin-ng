# 0033 — Name the state identity $I_e$ and add recompute to the CTAM server

Status: backlog
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [state identity and recompute](../gip/GIP-0003-mem-hard-ctam1/architecture/state-identity-and-recompute.md),
questions 7 and 8 of [issue 0032](0032-test-questions-for-the-user.md),
[issue 0030](0030-port-large-archive-ctam-tests.md)

A CTAM server that keeps its state loads its snapshots back without hashing anything, genesis
included, so neither `-ctamverifychain` nor the startup genesis check proves that the stored chain
derives from $B_0$. The network identity is called $S_0$, which ctam's notation already uses for
$B_0$ on disk, and no later base state has an identity at all.

The CTAM server 1.0 was written from scratch; the node's client was adapted to it. The server has
no trunk, and the node's side of the identity still carries the archive server's: the tag
`BNG/CTAM/TrunkS0/1`, the type `CtamTrunkHash`, the file `src/crypto/ctam_trunk_identity.h` whose
header describes `trunk_hash`, `GET /status`, commits and rewinds, the chain parameter
`ctam_trunk_s0_tag`, and `ctam_init_b0_with_random_blob_seed`, a per-network setting for a choice
the server fixes at `true`. The tests of the identity carry the same names, and one pins a value
the code no longer gives.

## Steps

ctam, on ctam's own board:

1. Replace the identity in `src/identity.rs` with the one formula of the design page, tag
   `BNG/CTAM/I/1`, with $I_0$ as its case $e = 0$; rename $S_0$ to $I_0$ in `doc/api/README.md` and
   the wiki.
2. `GET /info` reports `network_i0` in place of `network_s0_hash`, and `recomputed`.
3. Compute $I_e$ each time an epoch opens and write it into $S_e$'s `meta.json`.
4. `GET /blocks/{hash}/context` reports `n`, `seed` and `epoch_identity`.
5. Add recompute to `load()`, the `--recompute` flag and the `recompute` field of `POST /admin/reset`.
6. The three damage tests from the design page.

The node:

1. Rename the identity to $I_0$ throughout: `ComputeCtamS0`, `CtamTrunkHash` and its hex helpers,
   `CTAM_TRUNK_S0_TAG_V1`, `CTAM_S0_FLOOR_CONTEXT_SIZE`, `Consensus::Params::ctam_trunk_s0_tag`, and
   the files `src/crypto/ctam_trunk_identity.{h,cpp}`. Rewrite the header's description for the 1.0
   server: `GET /info`, ctam's `src/identity.rs`, and no `trunk_hash`.
2. Compute $I_0$ by the one formula and read `network_i0` in `CtamRestClient::Info()`; the
   handshake's mismatch message names the new inputs.
3. Remove the chain parameters `ctam_init_b0_with_random_blob_seed` and `ctam_trunk_s0_tag`: the
   formula has no flag byte and one tag.
4. `CtamRestClient::Context()` reads `n`, `seed` and `epoch_identity`.
5. `-ctamverifychain` sends `{"recompute": true}` with its reset.
6. Measure recompute on the chain of `feature_dual_pow.py`.
7. Read the rest of the node's CTAM client for the archive server's ideas, and fix or file what is
   found. Seen on 2026-12-04, not yet traced:
   - `CtamVerificationStatus::BRANCH_STATE_MISMATCH` is named for a code the 1.0 server does not
     have, and `StatusOf()` in `src/node/ctam_miner.cpp` gives it to every refusal but `bad-pow`,
     `bad-width`, `bad-height` and `bad-delta` included.
   - Comments in `src/validation.h`, `src/validation.cpp` and `src/node/blockstorage.cpp` describe
     a trunk that is rebuilt, reconciled and committed to.
   - `src/chain.h` and `src/primitives/block.h` link to a page under `doc/gip/accepted/`, a
     directory that no longer exists.

The tests:

1. Unit: rename `src/test/bng/ctam_trunk_identity_tests.cpp` with the file it tests, restate its
   fixed vectors for the one formula ($I_0$ is `c6ac561a…` with the shipped blob), and take the `trunk_hash` prose out of
   `src/test/bng/ctam_initial_state_tests.cpp`.
2. Functional framework: `test_framework/ctam_network_identity.py` and the handshake assertion in
   `test_framework/test_framework.py` follow the rename, the formula and `network_i0`. The
   vectors there and in the unit test are the cross-repo contract with ctam's `src/identity.rs`,
   so the three change in one step.
3. Port what [issue 0030](0030-port-large-archive-ctam-tests.md) found to survive of
   `ctam_chained_trunk_hash.py`: the identity, each of its inputs perturbed in turn, and the ids
   `-ctamverifychain` reproduces. It imports `test_framework.ctam_trunk_identity`, which is gone,
   and pins regtest's identity as `c5a1b4…` where the code gives `d0b3eb32…`. The rest of that
   test, and the other four that fail at the same import while still listed in `BASE_SCRIPTS`,
   stay with issue 0030.
4. `ctam_verifychain.py` asserts that `-ctamverifychain` runs a recompute.
5. The three damage tests, run through the node: a store damaged as on the design page, then
   `-ctamverifychain`, which reports the server's refusal.
6. Two servers that connected the same blocks answer alike on the context route, `epoch_identity`
   included, across an epoch boundary and after one of them is rebuilt.

## Done when

A CTAM server started with `--recompute` on a store with a damaged block id, delta byte or unread
base-state cell refuses to start and names the file; `-ctamverifychain` runs a recompute; no
document, symbol or test calls the network identity $S_0$ or names a trunk for it; the identity's
unit and functional tests pass against the one formula.
