# Blocks

`POST /blocks/connect` adds a block. `GET /blocks` and
`GET /blocks/{hash}/context` describe what has been added. None of them
returns state bits.

A block is **connected** once ctam holds an overlay for it. Connecting a block
does three things: it validates the header against a parent that is already
connected, it keeps the small delta and seed that the hashing produced, and it
gives the block an overlay of its own. From then on the block's context exists
inside ctam, so the block can be the parent of the next header, mined or
connected. A block that is not connected cannot be a parent, and asking about it
answers 404. Connecting changes no other block: the parent stops being a tip
only if this is its first child.

The genesis block is connected at startup from the header the server is
started with: height 0, address $(0, 0, 0)$, hashed against $B_0$, the state
before block 0, which the all-zero hash names and no route serves. So is
every block whose snapshot is on disk; see
[persistence](admin.md#persistence). [`POST /admin/reset`](admin.md#post-adminreset)
returns the server to these blocks.

## GET /blocks

What the server has connected, as branches.

```json
{
  "blocks": 52,
  "branches": 2,
  "tips": [
    {"hash": "<block hash>", "nHeight": 32},
    {"hash": "<block hash>", "nHeight": 30}
  ]
}
```

- `blocks` counts every connected block, genesis included.
- A **tip** is a connected block with no child. Each tip ends one branch, so
  `branches` is the number of tips, and a tip's `nHeight` is its branch's
  length from genesis.
- `tips` is sorted by `nHeight`, highest first, then by hash. ctam does not
  prefer one tip over another.

## POST /blocks/connect

Validate a header against its parent and connect it.

```json
{"header_hex": "<119 bytes hex>"}
```

The server checks, in order, and answers a refusal with its
[code](README.md#errors):

1. the header was not hashed before — else 409 `already-connected`, with the
   block's `hash`
2. `hashPrevBlock` is a connected block — else 404 `parent-not-connected`
3. `nHeight` is the parent's height + 1 — else 409 `bad-height`
4. `nMajorWorkCtxSize` is the parent context's $n$, or $n \pm 1$ when the
   parent closes an epoch — else 409 `bad-width`
5. the CTA-SHA256 digest against the parent's context meets `nBits` — else
   409 `bad-pow`

Step 5 hashes exactly as [`POST /mine`](mining.md#post-mine) does. The
addresses whose bit CTA-XOR changed become the block's small delta $d_i$, and
the window it ends on becomes the block's seed, where its child's CTA-XOR
starts. Neither is returned. The block gets an overlay of its own; its
parent's overlay, and every other, stays as it was.

Response `201`:

```json
{
  "hash": "<block hash>",
  "nHeight": 21,
  "address": {"e": 0, "k": 0, "l": 21},
  "digest": "<32 bytes hex>"
}
```

`digest` is the CTA-SHA256 digest that met `nBits`, and it is the block's
hash, so `hash` and `digest` are one value (see the
[conventions](README.md#conventions)). The digest is what BNG needs back: it
is the id under which the block enters its index, written in BNG's order
(see the [conventions](README.md#conventions)).

A header whose parent already has a child starts a new branch. Nothing else is
needed for a fork.

### Resize

There is no resize route. BNG decides the new $n$ and writes it in
`nMajorWorkCtxSize` of the first header of the new epoch. The server reads it
there and builds that header's base state at the new size: on +1 it seals the
added cells (memory-sealing, ctam's `doc/wiki/memory-sealing.hmd`), on −1 it drops the
upper half. The server does not check whether the change is right; that is
BNG's consensus. Each fork carries its own $n$ in its own headers, so two
forks may cross the same boundary at different sizes.

The server holds the state the first block of the new epoch declares and
hashes that block against it, not through its parent's overlay. At $+1$ it
seals the added cells from the hash of the block $g = 6$ blocks before the
new epoch, as the memory-sealing (ctam's `doc/wiki/memory-sealing.hmd`) card defines,
off its lock, the first time a header or a `POST /mine` at the new width
arrives below that closing block; forks below the same seed block share the
sealed cells. Each epoch-opening block writes the dump it opened on at its
width ([persistence](admin.md#persistence)), so a restart does not seal
again. The prototype does the same, and both are checked against one resize
vector (`examples/ctam-proto/tests/vectors/proto_resize_n10.json`).

### What a refusal means to BNG

BNG decides whether a header is valid from the digest this route returns
(`src/validation.cpp:4332-4354` on its GIP-0003 branch), so there is no
block BNG has accepted before the server answers, and a refusal is a
verification result rather than a failed commit. BNG sorts a server's
answers into valid, invalid, and three states in which it cannot tell and
neither accepts the header nor punishes the peer. The checks above fall into
those classes:

| Answer | To BNG |
| --- | --- |
| `201` | valid; `digest` is the block's hash |
| 409 `bad-pow` | invalid |
| 409 `already-connected` | valid, and `hash` in the body is the block's hash; what a client that lost the `201` gets back |
| 404 `parent-not-connected` | cannot tell; the server lacks the lineage, and BNG connects the missing ancestors and asks again |
| 409 `bad-height`, `bad-width` | cannot tell; BNG checks both against its schedule before calling, so this is a disagreement between the two sides |
| no answer, 5xx | cannot tell; the server is unavailable |

BNG reads the class from the `code` in the error body, not from the status
([errors](README.md#errors)).

## GET /blocks/{hash}/context

The context block `{hash}` leaves behind: its block state $b_i$, which its
children are hashed against. The route describes the context and never
returns its bits.

```json
{"hash": "<block hash>", "nHeight": 21, "address": {"e": 0, "k": 0, "l": 21}}
```

`address` is $(e, k, l)$ for `nHeight`: epoch, big period 0..6, slot 0..143
(see notation, ctam's `doc/wiki/notation.hmd`).

404 means the block is not connected. This is how a client asks whether it is.

## GET /blocks/{hash}/cells

Not implemented yet. The memory cells (ctam's `doc/wiki/memory-sealing.hmd`) of
the context block `{hash}` leaves. What the route returns is
[open](open-questions.md#get-blockshashcells); like every route, it returns
no state bits. BNG has no caller for it.
