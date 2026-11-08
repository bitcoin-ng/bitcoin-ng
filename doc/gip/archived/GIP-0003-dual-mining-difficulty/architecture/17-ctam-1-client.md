# The node on the CTAM server 1.0 — plan

How the node on `feat/GIP-0003-mem-hard-ctam1` moves from the archive's CTAM server to ctam 1.0,
and how this branch stays in step with the ctam repository while it does. The work items are in
[`STATUS.md`](../STATUS.md) (H-04, X-12 to X-14, O-11 to O-13, T-13, D-04); this page orders them
and says what each waits on. It carries no checklist of its own.

**Built against:** ctam `a9e1b9a` (`/Users/yy/code/bitcoin-ng/ctam`). Bump this line when the
branch syncs to a newer ctam commit, in the same commit as the code that follows it.

## Scope: regtest on the Python prototype

This branch makes the node work on **regtest** against the Python prototype. That is enough to
build and test every client change of CTAM-0009, at the floor width $n = 27$, with a proof-of-work
limit loose enough that any nonce passes.

The next step after this branch is the Rust ctam server 1.0, written to the ctam repository's
`doc/` and its prototype, and fast enough to mine. Mainnet, testnet, testnet4 and signet wait for
it: their genesis blocks are re-mined, and mining is measured, only against that server. Until
then their `hashGenesisBlock` values describe the nonce-last header and are stale.

## The contract

Three documents in the ctam repository are the contract. This branch implements them and does not
restate them:

- **CTAM-0009, BNG client alignment to ctam 1.0** (`doc/proposals/CTAM-0009/README.md`): every
  client change — handshake, verification by connect, lineage repair, mining by nonce ranges,
  startup, the epoch boundary, the client type, the test plan.
- **CTAM-0010, The nonce comes first in the header** (`doc/proposals/CTAM-0010/README.md`): the
  header's field order, and the proof of work $f(h) = \text{CTA-SHA256}(\text{CTA-SHA256}(h))$
  through one CTA-XOR, `nMinorWorkRounds` injections per pass, the block's small delta every
  write of both passes. This is `cta_sha256d`.
- **The ctam REST API** (`doc/api/README.md`): seven routes, the hex order of a block hash
  (`uint256::ToString()`), and eight error codes the node dispatches on.

The ctam server today is the Python prototype `examples/ctam-proto`, started as
`python3 -m ctam_proto.server --n 27 --genesis-header <hex> --blob <path> [--data-dir]
--port 0`. The blob is the archive's `minrndseed.blob`, $2^{27}$ bits, whose SHA-256 is
`ctam_resize_seed_blob_sha256` in the chain parameters. The blob is $B_0$, the state genesis is
hashed against, so every network pins `ctam_init_b0_with_random_blob_seed = true` and the node derives the
prototype's `network_s0_hash`. The bootstrap finds the blob
at `minrndseed.blob` in the ctam checkout, or at `CTAM_SEED_BLOB`. The Rust crate in the ctam repository is a stub. `examples/bng-proto` is a
headers-only node on that server, written to CTAM-0009, and is this branch's executable
reference: each of its tests pins one behaviour the node must have, and what it costs in server
calls.

## How the two repositories stay in step

- **Who leads.** ctam leads on the API, the server's behaviour, and the words overlay, branch,
  journal and snapshot. BNG leads on the header, the block identity and how that identity is
  encoded. A change lands first on the side that leads, then the other side follows.
- **bng-proto first.** Before a behaviour is written in C++, it exists and is tested in
  bng-proto. If the node needs something bng-proto does not do, it is added there first, against
  the real server, and only then ported. A server change the node turns out to need is raised in
  ctam's `doc/issues/`, not worked around in the node.
- **One pinned commit.** The node builds against the ctam commit named above. The test bootstrap
  takes the checkout from `CTAM_REPO_ROOT` as it does today; a sync is a bump of that commit plus
  whatever code the contract change requires.
- **Shared vectors.** ctam-proto produces header and digest vectors at a small $n$: header hex in
  the new order, parent, digest in `uint256::ToString()` order. The C++ unit tests pin them
  verbatim, which is H-02 with vectors that come from the server the node talks to.

## Order of work

Each step is one or more commits on this branch. The C++ unit suite is run at the branch point
first, so each step has a baseline to compare against; the functional suite has none (T-01) and
cannot run until step 1.

1. **The bootstrap starts ctam-proto (X-12).** `test/ctam/ctam_server_bootstrap.py` stops building
   Rust and launches the prototype with $n = 27$, the blob, and regtest's genesis header. It
   waits on step 2 for the genesis header bytes, so the two land together.
2. **Nonce first (H-04).** `CBlockHeader` and its serializer in `src/primitives/block.h` take
   CTAM-0010's order; the comment there defending a trailing nonce goes. Every `nonce_offset` use
   (`ctam_client`, `ctam_mining`, `ctam_miner`, `bitcoin-util`, `rpc/mining`, two unit test files)
   becomes offset 0 or disappears with the job-based mining of step 4. Regtest's genesis is
   re-mined with `cta_sha256d` against $B_0$, and its nonce and `hashGenesisBlock` in
   `src/kernel/chainparams.cpp` are replaced. Caches and hard-coded hashes follow (H-03).
3. **The client type (X-13).** `CtamRestClient` shrinks to `Info`, `Blocks`, `Context`,
   `Connect`, `Mine`, `AdminReset`, and maps the eight error codes onto the node's outcomes
   (CTAM-0009, the client type and header verification). Its unit tests run against a mock server.
4. **Verify, mine, start (O-11, O-12, O-13).** Header verification becomes a connect with lineage
   repair; mining becomes a loop of nonce ranges followed by a connect; startup becomes "connect
   what the server lacks from its highest tip on my chain". The hooks that follow the active
   chain, the branch cache, the trunk mutex and the generation counter are deleted with them.
   Each lands with its bng-proto counterpart named in the commit.
5. **Regtest periods (X-14).** Retarget interval 1008 on every network, regtest timespan one
   week, retargeting off by default on regtest, no resize call (CTAM-0009, the epoch boundary).
6. **The functional suite (T-13).** Rewritten per CTAM-0009's test plan; the first full run is
   recorded and closes T-01. The table below maps bng-proto's tests onto the node's.
7. **Documents (D-04).** `doc/ctam/` takes ctam 1.0's API in place of the 0.7.2 copy, the
   orchestration records are archived, and `CLAUDE.md`'s trunk vocabulary is retired with the
   code that used it.

When step 4 lands, the trunk-era items in STATUS.md that have no subject left (the O and L
groups, X-02, X-03, X-06, X-07, X-09 to X-11) are reviewed one by one and closed into
[`ChangeLog.md`](../ChangeLog.md) as retired with the trunk, or kept if they survive.

## bng-proto's tests and the node's

| bng-proto test | Where the node pins it |
| --- | --- |
| the hash is the digest and ids are stored, not derived | unit: `ctam_miner_tests.cpp`; H-02 vectors |
| handshake refuses another network | functional: `ctam_trunk_identity.py`, rewritten to `GET /info` |
| every verdict and what each costs | unit: the outcome table, one case per row, mock server |
| a batch stops at the first bad header | functional: `p2p_header_height_claims.py` neighbourhood |
| two nodes on one server agree on every hash | functional: `ctam_cross_node_trunk_identity.py`, rewritten |
| reorg by chainwork, then invalidate and reconsider | functional: the reorg scenarios |
| a server that lost its state is repaired from the index | functional: `ctam_restart_coordination.py` |
| startup connects what the server lacks and nothing more | unit: startup selection; functional: restart |
| verify-chain resets and reconnects everything | functional: `-ctamverifychain` (T-05) |
| the first epoch closes and everything comes back from disk | functional: restart across a 1008-block boundary |

## Deferred

- The other networks' genesis blocks, and every mining measurement, until the Rust server.
- The resize at an epoch boundary (ctam issue 0004, F-06). Regtest never resizes with retargeting
  off.
- The cost of a restart (F-11).
- The Rust server itself, which the bootstrap starts instead of the prototype when it exists.
