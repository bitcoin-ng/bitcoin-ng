# 0032 — Questions the functional tests put to the user

Status: blocked, on the user's answers
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [issue 0029](archive/0029-fix-failures-needing-no-decision.md),
[`../gip/GIP-0003-mem-hard-ctam1/tests/causes.md`](../gip/GIP-0003-mem-hard-ctam1/tests/causes.md)

Each failure below is a place where a test written for Bitcoin Core and the
BNG node disagree, and the node's choice may be deliberate. No code changes
until the user answers. Each answer moves its work to the issue named, or to a
new one.

## 1. A resubmitted invalid header: `duplicate-invalid` or its reason?

`mining_basic.py` submits a header with a time too old and gets
`time-too-old`; after 10 more blocks it submits the same header and expects
`time-too-old` again. BNG answers `duplicate-invalid`. BNG remembers the
preimage of every refused header except one refused for a time too far in the
future (`CacheRejectedHeaderPreimage`, `src/validation.cpp:4450-4458`), and
answers from that cache before any check (`ProcessBlockHeader`,
`src/validation.cpp:4464-4468`). Core does not remember a refused header and
checks it again. The same cache turns the test's next resubmission,
`bad-prevblk`, into `duplicate-invalid`.

- **Keep the cache**: the test expects `duplicate-invalid` on resubmission.
  Cheap.
- **Answer with the reason**: store the refusal's reason with the preimage, or
  drop the cache. Cheap to medium; a resubmitted header costs a CTAM round
  trip again if the cache goes.

Answered 2026-12-27: answer with the reason, `time-too-old`. Done: the cache is
gone, a refused header is checked again as Core does, and `mining_basic.py`
passes. Only a header refused for its proof of work costs a round trip again.
The cache also kept refusing a header after its invalid parent was
reconsidered; `rpc_invalidateblock.py` checks that it is accepted.

## 2. `feature_config_args.py` skipped whole at its testnet4 step

The framework now gives every node its CTAM server on the command line, so
the test passes its testnet3 step. Its testnet4 step starts a node on
testnet4, which is deferred to GIP-0008 (issue 0027); the framework raises a
skip, and the checks after that step do not run.

- **Accept the skip** until issue 0027. No work.
- **Skip only the testnet4 step** in the test, and keep the rest. Cheap; a
  per-test edit.

## 3. `feature_loadblock.py`: port linearize, or skip the test?

`contrib/linearize/linearize-data.py` reads 80-byte headers and keys a block by
SHA256d of its header. A BNG header is 119 bytes and its id is the CTA-SHA256
digest, which needs the parent's CTAM state; no block in the files matches the
hash list, and the test imports none of its 100 blocks.

- **Port linearize**: parse 119-byte headers, and match blocks by an id the
  script can compute, such as the header's preimage id, fetched with the hash
  list over RPC. Medium.
- **Skip the test** with the reason, until linearize is ported. No work.

Answered 2026-11-08: port linearize. Done: the hash list carries each block's
preimage id beside its block id, and `feature_loadblock.py` passes.

## 4. `p2p_unrequested_blocks.py`: punish a block with an unknown parent?

Core disconnects a peer that sends a block whose parent it lacks. BNG's
`MaybePunishNodeForBlock` does not punish `BLOCK_MISSING_PREV`
(`src/net_processing.cpp:1804-1807`); the node logs `prev-blk-not-found` and
keeps the peer.

- **Punish as Core does**: one line. Cheap.
- **Keep the peer**: the test expects no disconnect at that step. Cheap.

Answered 2026-12-17: punish as Core does. Done: `BLOCK_MISSING_PREV` is
misbehaviour in `MaybePunishNodeForBlock`, and `p2p_unrequested_blocks.py` and
`p2p_mutated_blocks.py` pass. A headers batch or a compact block whose first
parent is unknown still gets a `getheaders` and no punishment, because its
handler returns before any header is processed; a headers batch that attaches
and then names an unknown parent is punished. `p2p_header_height_claims.py`
checks both.

## 5. Issue 0004: the low-work header prefilter on min-difficulty networks

`p2p_headers_sync_with_minchainwork.py` expects a node with
`-minimumchainwork` to ignore a low-work header chain. BNG runs the prefilter
only where min-difficulty blocks are not allowed
(`!consensus.fPowAllowMinDifficultyBlocks`, `src/net_processing.cpp:2832`), so
on regtest it never runs. Core has no such condition.

- **Run it on every network**, as Core does; the test waits for BNG's message,
  "Ignoring low-work tentative header run". Medium.
- **Keep it off** there; the test moves to a network without min-difficulty
  blocks. Medium.

## 6. Issue 0002: the two `trunk_hash` tests

`ctam_cross_node_trunk_identity.py` and `ctam_reindex_state_identity.py` check
that `trunk_hash`, chained once per trunk commit and restored on a rewind, is
the same on two nodes holding the same chain, and the same after a reindex.
Under the CTAM server 1.0 there is no trunk and no `trunk_hash`; what remains
comparable is `(height, block hash)`, which the cross-node test's own docstring
names as the right question.

- **Delete both**: the property is the trunk's. No work.
- **Port to the server's state**: compare the snapshots of the two servers, or
  of one server before and after a reindex, read gray-box from their state
  directories. Medium.

**Answered 2026-11-08:** neither. Both tests are dropped and replaced by two
new ones: `ctam_server_restart.py`, in which the server keeps the blocks it
connected across a restart and the node mines on top, and
`ctam_verifychain.py`, in which `-ctamverifychain` re-proves the chain, against
the server's own state and against a wiped one, and the chain keeps growing
after each cycle. Done in [issue 0002](archive/0002-port-archive-ctam-tests.md). The restart
test has since been folded into `ctam_server_store.py`.

## 7. Should `-ctamverifychain` hash the chain again?

`VerifyCtamChainByReplay` resets the server (`client.AdminReset()`,
`src/validation.cpp:4964`) and reconnects every block. A reset reloads every
snapshot on disk, and the framework starts every server with a data
directory, so each reconnect is answered `already-connected` from disk, and
the loader does not check the stored hash. `ctam_chained_trunk_hash.py` and
`feature_dual_pow.py` test this path.

- **Stored hashes are enough**: the tests check the ids it reports. Cheap.
- **Hash again**: the replay runs against a server without its state, or one
  that checks the stored hashes on load. Medium; touches ctam or the node.

Answered 2026-11-18: hash again, in the CTAM server. Loading stays the default;
a recompute mode derives every stored block from $B_0$ again, and
`-ctamverifychain` asks for it. Design in
[state identity and recompute](../gip/GIP-0003-mem-hard-ctam1/architecture/state-identity-and-recompute.md),
work in [issue 0033](0033-state-identity-and-recompute.md).

## 8. A state identity across a rebuild

`ctam_chained_trunk_hash.py` and `ctam_restart_coordination.py` assert that
`trunk_hash` comes out the same after a rebuild or a server restart. Is a
state identity still wanted, for example the snapshot bytes on disk compared
gray-box, or are the block ids enough? Same choice as question 6.

The proposed $I_e$ in
[state identity and recompute](../gip/GIP-0003-mem-hard-ctam1/architecture/state-identity-and-recompute.md)
is one answer: block ids cover only the cells hashing read, $I_e$ the whole state.

Answered 2026-12-18: block ids are enough for the tests of the store.
`ctam_server_store.py` checks which blocks the server holds and that every
block keeps its id; a state identity is $I_e$, in
[issue 0033](0033-state-identity-and-recompute.md).

## 9. One CTAM server per node, or may nodes share one?

`ctam_node_isolation.py` calls a shared server a correctness failure, and the
framework says servers are never shared across nodes
(`test/functional/test_framework/test_framework.py:176-178`). The 1.0
documents let several nodes on one network share a server.

- **One per node stays a requirement**: the test keeps its config and
  process checks.
- **Only a test convenience**: those checks go.

Answered 2026-12-18: only a test convenience. Nodes on one network may share
a server, as the 1.0 documents say; the framework still starts one a node, so
tests share no state. `ctam_node_isolation.py` is deleted
([issue 0030](archive/0030-port-large-archive-ctam-tests.md)).

## 10. Should BNG keep a test of the server's contract?

`interface_ctam_rest_mining.py` drives the server's routes with no node. Keep
it, about 60 lines against the seven routes and perhaps the `already-mining`
and connect refusals, or leave the contract to ctam's own tests and delete it?

Answered 2026-12-18: delete it. The contract is ctam's, tested in its
`tests/api.rs` and `tests/concurrency.rs`; BNG's side of it is the node's
client, which every functional test runs against a real server.

## 11. `feature_dual_pow.py` at 1008-block boundaries

Crossing two or three dial boundaries means mining about 2000 to 4000 blocks
through `/mine` in one extended test. Is that run time acceptable, or does the
dial arithmetic move to a C++ unit test, keeping one real +1 boundary end to
end?

Answered 2026-11-18: rewrite the test at 1008 scale. Measured first: one
node mining through the release `ctam` binary took 54 s for 3124 blocks,
8–23 ms a block, across the energy boundary at 1008 and memory boundaries to
ctx 28 and 29. Done: `feature_dual_pow.py` mines 5040 blocks: energy at 1008;
memory 27 → 28 → 29 → 28 → 29 at 2016, 3024, 4032 and 5040; refuses
unscheduled widths and heights; holds a fork that crosses 5040 at 27 beside
the chain at 29; and replays the chain with `-ctamverifychain` against a wiped
server. It passes in 120 s and stays in the extended list.

## 12. What `mining_mainnet.py` should establish on BNG's mainnet

Details in [issue 0031](0031-mining-mainnet-bng-scenario.md).

1. Which boundaries: only the first energy boundary at 1008, or a memory
   boundary too? At 120 s spacing both boundaries before 2016 are energy
   boundaries; a memory boundary needs a timestamp past the first week.
2. Which value at the boundary: the maximal raise, `0x1e3fffc0` (computed by
   hand, not run), or another?
3. If a memory boundary is in it: +1 (seals a 2^28-bit state)? −1 is
   impossible from the floor of 27.
4. Is the chain mined once and stored as (time, nonce) pairs, or mined every
   run (about 65 000 tries a block at `0x1f00ffff`)?
5. Mainnet cannot mock time, so a stored chain is dated between the genesis
   time and the run. Is a chain dated early 2026 acceptable?
6. Does the check of block 1's historical target stay?

Answered 2026-11-08:

1. Both: an energy boundary at 1008, then a memory boundary at 2016.
2. The smallest raise that shows in `nBits`, not the maximal one: the chain
   starts at the easiest difficulty and stays near it.
3. +1 at 2016, sealing a 2^28-bit state.
4. Mined once and stored as (time, nonce) pairs.
5. Yes. Dates are offsets from the genesis time, and the test never touches
   the clock: blocks 1–1007 in week 0, block 1008 just past day 7, blocks
   1009–2015 within 3.5 days of it. A new mainnet genesis means mining the
   chain again, a check in
   [GIP-0006](../gip/GIP-0006-pre-genesis-checks/README.md).
6. It stays; every check is an RPC report of a difficulty, and
   `getmininginfo`'s `next` also reports `major_work_ctx_size`.

## Done when

Every question has an answer recorded here, and the work it calls for is an
issue or done.
