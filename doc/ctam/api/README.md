# ctam REST API

**Version: ctam 1.0.0.** A copy of `doc/api/` of the ctam repository, the
contract BNG's client (`src/crypto/ctam_client.h`) is written against. Paths in
these pages are the ctam repository's unless they name BNG's GIP-0003 branch.
How the copy is kept in step is in [SYNC](SYNC.md); how BNG uses the routes is
in [the client page](../README.md).

The REST API of the ctam server (`src/server.rs`) and of the prototype it was
validated as (`examples/ctam-proto/ctam_proto/server.py`); both give the
same answers.

ctam does two things with a block header: it **mines** it and it **connects**
it. Both hash the header with CTA-SHA256 against its parent's context, the
block state $b_{i-1}$ that the parent left behind. Mining keeps nothing.
Connecting keeps the context the new block leaves, as an
overlay (ctam's `doc/wiki/overlay.hmd`), so the block's own children can be hashed
against it.

One server owns one `CtaMachine`: a genesis base state $B_0$ of $2^{n}$ bits,
and an overlay for every block it has connected. The routes below check the
server, and the [admin](admin.md) operations reset it; its base states are
[persisted](admin.md#persistence) to disk.

**The API never serves state.** A context is $2^{n}$ bits: it grows
exponentially with $n$ and can reach gigabytes, and only the hashing inside the
server reads it. The reason is size, so it holds for every route, admin and test
ones included. Routes describe a context by its block: hash, height, address.
No route returns a bit of a state or of a delta, and none hashes anything but a
119-byte header: a short payload of the caller's choosing, hashed with one
CTA-XOR injection, would read the state out through the digest.

**Answers do not change.** A block is addressed by its hash and nothing else.
Its overlay never moves and is never written, so every answer about a block
stays the same until the server is [reset](admin.md#post-adminreset). A fork is
a second child of an existing block. There are no routes to rewind,
fast-forward or commit: doing much orchestration on the client side proved a
bad idea. Nothing takes the place of the archive's commit. BNG decides whether
a header is valid from the digest the server returns, so connecting a block
*is* its verification, and a refusal is a verification result; see
[what a refusal means to BNG](blocks.md#what-a-refusal-means-to-bng).

## Routes

| Method | Path | Does |
| --- | --- | --- |
| GET | [`/health`](#get-health) | the server is up |
| GET | [`/info`](#get-info) | version, network identity, $n$, genesis hash, a block and branch count |
| POST | [`/mine`](mining.md#post-mine) | search a nonce range for a header that meets its `nBits` |
| GET | [`/blocks`](blocks.md#get-blocks) | block count, branches, and their tips |
| POST | [`/blocks/connect`](blocks.md#post-blocksconnect) | validate a header against its parent and connect it |
| GET | [`/blocks/{hash}/context`](blocks.md#get-blockshashcontext) | height and address $(e, k, l)$ of the context a block leaves |
| POST | [`/admin/reset`](admin.md#post-adminreset) | forget every block but genesis and the base states on disk |

One more route has no implementation yet:
[`GET /blocks/{hash}/cells`](blocks.md#get-blockshashcells). There is no
resize route; the header carries the new size ([resize](blocks.md#resize)).
What the API still waits on is in [open questions](open-questions.md).

## A client's calls

How a client in BNG's role uses the routes. The node in
`examples/bng-proto/` plays that role in full, with a block index, a work
schedule, verdicts and startup reconciliation; the toy chain in
`examples/ctam-proto/toychain/` makes the same calls for one chain.

1. **Start.** `GET /info`. Check that `network_s0_hash` matches the client's
   own, and that `n` and `genesis` are the client's chain. The toy chain checks
   only `n` and `genesis`.
2. **Mine.** Build a header on the parent it extends, and call
   [`POST /mine`](mining.md#post-mine) with one nonce range after another until
   one is found. Then connect the header it returns.
3. **Receive.** For a header from elsewhere whose parent the client holds,
   [`POST /blocks/connect`](blocks.md#post-blocksconnect). The `201` carries
   the digest, which is the block's hash; the client checks it against
   `nBits` as it would any proof of work and accepts the block under that
   hash. A 409 for a digest that misses the target means the header is
   invalid. A 404 means the server does not hold the parent: the client walks
   back along its own chain until
   [`GET /blocks/{hash}/context`](blocks.md#get-blockshashcontext) answers,
   connects the headers from there in order, and asks again. The client never
   sends a header whose parent it does not hold.
4. **Fork.** Connect a header whose parent already has a child. Nothing is
   rewound; both branches stay connected, and
   [`GET /blocks`](blocks.md#get-blocks) lists their tips.
5. **Catch up.** Connect the missing headers in order, each one as in step 3.
   A mined block is connected the same way, by step 2, and is then handed to
   the client's own block processing with its hash already known, so it is
   not hashed twice.
6. **Restart.** With `--data-dir`, the server comes back with genesis and the
   base states on disk. The client reads [`GET /blocks`](blocks.md#get-blocks),
   looks each tip up in its own chain, takes the highest tip that is an
   ancestor of its active tip, and connects every header after it, in order;
   with no such tip it starts after genesis. A tip that is not on the client's
   chain is a branch the server holds and nothing more. Nothing is rewound and
   nothing is reset. [`POST /admin/reset`](admin.md#post-adminreset) brings a
   running server to the same starting point.

## GET /health

```json
{"status": "ok"}
```

Answers as soon as the server listens. It reads nothing.

## GET /info

The check a client makes at startup, before it sends a header.

```json
{
  "ctam_version": "1.0.0",
  "network_s0_hash": "<32 bytes hex>",
  "resize_seed_blob_sha256": "<32 bytes hex>",
  "n": 27,
  "width": 134217728,
  "genesis": "<genesis hash>",
  "epoch_blocks": 1008,
  "big_period_blocks": 144,
  "blocks": 52,
  "branches": 2
}
```

- `ctam_version` is the version of the server, `1.0.0` for both.
- `network_s0_hash` is the network identity $S_0$. It is computed from
  configuration alone, never from a state, so it never moves:

  ```text
  network_s0_hash = SHA256(t || t || u64le(27) || resize_seed_blob_sha256 || 0x01)
  t               = SHA256("BNG/CTAM/TrunkS0/1")
  ```

  27 is the floor of `nCtamMajorDiff`, pinned whatever the live $n$, and
  `0x01` says that $B_0$, the state before genesis, is the blob, never all
  zeros; BNG pins it as `ctam_init_b0_with_random_blob_seed = true`. This is
  archive/master's derivation: with archive/master's default blob it gives
  `d0b3eb3254f24b7f2854fe9c63614f8bf08009f825f48ab7c5462f9f36034ac7`. BNG
  computes the same value from its chain parameters and refuses to start on a
  mismatch.
- `resize_seed_blob_sha256` is the SHA-256 of the $2^{n}$ bits of $B_0$,
  whether they come from `--blob` or from `--seed`.
- `n` and `width` describe $B_0$, the state before genesis: $2^{n}$ bits,
  the width every chain on this server starts at. A later epoch's states
  may be one step wider or narrower ([resize](blocks.md#resize)); what
  `GET /info` should say about them is [open](open-questions.md#n-in-get-info-after-a-resize).
- `genesis` is the hash of the genesis block, the digest of its header
  against the state before it, which the server derives at startup.
- `epoch_blocks` and `big_period_blocks` are the fixed period lengths.
- `blocks` and `branches` count as [`GET /blocks`](blocks.md#get-blocks) does,
  without listing the tips, which that route serves. At startup BNG reads
  only `network_s0_hash`, and nothing more is needed here.

## Conventions

**Bodies.** Requests and responses are JSON objects with `Content-Type:
application/json`. A POST without a body is read as `{}`.

**Bytes.** Lowercase hex. A header is written in the order its bytes are
serialized; a block hash is written as BNG's `uint256::ToString()` writes it.

**Block hash.** The digest of the 119-byte header against its parent's
context, CTA-SHA256 applied twice ([mining](mining.md#post-mine)): the same
32 bytes that are the block's proof of work. BNG keys its block index by this
digest and has no other block hash
(`src/node/blockstorage.cpp:246-257` on its GIP-0003 branch). So a block's
hash is known only once it has been hashed: `POST /mine` and
`POST /blocks/connect` return it, and a header's `hashPrevBlock` holds the
parent's digest. Two identical headers hashed against two parents are two
blocks. The API writes a block hash as BNG renders it, `uint256::ToString()`:
the digest's bytes reversed, so the hex reads as the number `nBits` bounds,
leading zeros first. This holds for `{hash}` in a route path and for `hash`,
`digest` and `genesis` in a response. Inside `header_hex`, `hashPrevBlock`
keeps its serialized order, which is digest order. Route paths accept `[0-9A-Za-z]+`. The double SHA-256 of the header bytes is a key
the server keeps for itself, to know a header it has already hashed; it names
no block and is on no route.

**Header.** `header_hex` is exactly 119 bytes and follows `CBlockHeader` on
BNG's GIP-0003 branch, confirmed field for field against
`src/primitives/block.h`, with one change: `nNonce` comes first, so that every
CTA-XOR call depends on the nonce
(CTAM-0010, ctam's `doc/proposals/CTAM-0010/README.md`). Integers are little-endian, fields
in this order (`ctam_proto/header.py`):

| Field | Type | Read by ctam as |
| --- | --- | --- |
| `nNonce` | uint32 | — |
| `nVersion` | int32 | — |
| `hashPrevBlock` | 32 bytes | the parent block's hash |
| `hashMerkleRoot` | 32 bytes | — |
| `hashHistoryMMRRoot` | 32 bytes | carried, unused |
| `nTime` | uint32 | — |
| `nBits` | uint32 | the proof-of-work target |
| `nMajorWorkCtxSize` | uint16 | $n$; the parent context's $n$, or $n \pm 1$ where the parent closes an epoch ([resize](blocks.md#resize)) |
| `nMinorWorkRounds` | uint8 | CTA-XOR injections in CTA-SHA256 |
| `nHeight` | uint32 | must be the parent's height + 1 |

## Errors

An error answers `{"error": "<message>"}` with one of these statuses:

| Status | When |
| --- | --- |
| 400 | the request cannot be read: body not JSON, a field missing or of the wrong type, hex that does not decode, a header not 119 bytes |
| 404 | an unknown block hash, including an unknown parent; an unknown route |
| 409 | `POST /blocks/connect` refused the header: already connected, wrong height, wrong `nMajorWorkCtxSize`, or a digest that does not meet `nBits` |
| 501 | an HTTP method other than GET or POST; answered with an HTML page, not JSON |
| 408, 413 | a request not read or answered within the server's timeouts, or a body over 1 MiB; the connection is closed |

Every error body also carries a `code`, the word a client dispatches on,
since the status alone does not say whether a header is invalid or whether
the server cannot tell:

| Code | Status | Means |
| --- | --- | --- |
| `bad-request` | 400 | the request cannot be read |
| `not-found` | 404 | no such block, or no such route |
| `parent-not-connected` | 404 | `hashPrevBlock` is not a connected block; the client connects the lineage first |
| `already-connected` | 409 | the header was hashed before; `hash` in the body is the block's hash |
| `bad-height` | 409 | `nHeight` is not the parent's height plus one |
| `bad-width` | 409 | `nMajorWorkCtxSize` is not the parent context's $n$, nor $n \pm 1$ when the parent closes an epoch |
| `bad-pow` | 409 | the digest does not meet `nBits`: the header is invalid |
| `bad-delta` | 409 | an address outside the state, which only the in-process API can produce |
| `already-mining` | 409 | a nonce search is running; the client connects, or asks again later |

## Running

The Rust server and the prototype take the same flags:

```sh
cargo build --release
target/release/ctam --genesis-header <119 bytes hex> \
  [--blob minrndseed.blob | --seed 0 [--n 27]] \
  [--data-dir <dir>] [--host 127.0.0.1] [--port 8080] [--quiet] \
  [--hash-threads <cores - 1>] [--read-timeout 10s] [--write-timeout 10s] \
  [--max-connections 1024]

cd examples/ctam-proto
python3 -m ctam_proto.server --genesis-header <119 bytes hex> \
  [--blob minrndseed.blob | --seed 0 [--n 27]] \
  [--data-dir <dir>] [--host 127.0.0.1] [--port 8080] [--quiet]
```

`--blob` loads the blob, which is the state before genesis, $B_0$, and its
length is what fixes the initial $n$: a blob of $2^{n}$ bits. Without it, a
random state from `--seed` stands in, and `--n` says how wide; it is 27 if
omitted, the floor BNG starts every network at.
Connections are kept open, HTTP/1.1, so a client sends
every request over one. `--genesis-header` is the
genesis block's header; the server hashes it against $B_0$, connects it, and
serves its hash as `genesis`. `--port 0` picks a free port.

`--data-dir` is where snapshots are written and loaded from; see
[persistence](admin.md#persistence). Without it the server keeps everything in
memory: a restart begins again from genesis alone, and a client restores it by
connecting the headers again, in order.

The Rust server runs on Tokio with axum in front and bounds every request
(CTAM-0011, ctam's `doc/proposals/CTAM-0011/README.md`). `--hash-threads` is how many
headers `POST /blocks/connect` hashes at once, on a pool of blocking threads
bounded by the cores and independent of the number of open connections; a
connect waits for a permit. `--read-timeout` bounds reading a request head or
body, and also closes a keep-alive connection that has sent nothing for that
long, so a client that holds a connection idle reconnects, as BNG's client
already does once on a reused connection. `--write-timeout` bounds producing
a reply on every route but `POST /mine`. `--max-connections` caps the open
connections; beyond it accepting waits and nothing is refused. Bodies are
limited to 1 MiB. On `SIGINT` or `SIGTERM` the server stops accepting, lets
in-flight requests finish, writes every snapshot still queued, and exits.
The prototype has none of these flags and serves one thread per connection.

`ctam_proto/client.py` calls every route, and `toychain/` drives a chain
through it. `cargo run --release --example hashrate` measures hashes per
second in-process and `cargo run --release --example connectrate` connects
per second from 1 to 64 clients; `scripts/measure-regtest.sh` measures a BNG
node mining against the binary.
