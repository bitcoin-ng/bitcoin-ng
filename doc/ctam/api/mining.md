# Mining

`POST /mine` hashes candidate headers against their parent's context and
stores nothing. It reads only overlays, which never change, so a search runs
concurrently with [`POST /blocks/connect`](blocks.md#post-blocksconnect) and
every other route. The server runs one search at a time, on a thread of its
own that never takes a core from hashing: a second `POST /mine` while one
runs is refused 409 `already-mining`, and there is no queue. The client that
is refused has nothing to wait for: either the running search is its own
earlier range, or another client is mining this server, and in both cases
the right next call is the client's to make, usually the connect of a block
someone found. A search stops at its next nonce when its request is dropped,
so a client that closes the connection or gives up at its own timeout frees
the thread.

**CTA-SHA256** is SHA-256 whose working state passes through CTA-XOR after
`nMinorWorkRounds` evenly spaced rounds. CTA-XOR reads the parent's context
$b_{i-1}$ and starts its window at the parent's seed. Its writes are collected
on the side; the parent is never written. With 0 rounds the digest is plain
SHA-256.

**A header is hashed twice.** Its digest is CTA-SHA256 of the 119 bytes, then
CTA-SHA256 of that 32-byte digest, both through one CTA-XOR: the second pass
reads the first pass's writes and runs `nMinorWorkRounds` injections of its
own. A block's small delta is every write of both passes
(CTAM-0010, ctam's `doc/proposals/CTAM-0010/README.md`).

**Proof of work.** The digest is read as a little-endian integer, and must not
exceed the target that `nBits` encodes in Bitcoin's compact form.

## POST /mine

Search a nonce range for a header whose CTA-SHA256 digest meets its `nBits`.

```json
{"header_hex": "<119 bytes hex>", "nonce_start": 0, "nonce_end": 4095}
```

The parent is the header's `hashPrevBlock`; an unknown parent answers 404.
Nonces are tried from `nonce_start` to `nonce_end` inclusive, in order, and the
search stops at the first that passes. Only the nonce and `nBits` matter here;
height is checked when the block is connected. So is `nMajorWorkCtxSize`,
except where the parent closes an epoch: there the width decides the state
the header is hashed against ([resize](blocks.md#resize)), and a width the
connect would refuse is refused here too, 409 `bad-width`.

Response `200`, found:

```json
{"found": true, "nonce": 37, "header_hex": "<119 bytes hex>", "digest": "<32 bytes hex>"}
```

`header_hex` is the request header with `nNonce` set to `nonce`, ready for
[`POST /blocks/connect`](blocks.md#post-blocksconnect).

Response `200`, not found:

```json
{"found": false}
```

The call returns only once the range is exhausted, so a caller sizes the range
to its timeout and then asks again with the next one. It is the one route
without a server-side reply timeout; a search that outlives its client is
cancelled by the client going away.
