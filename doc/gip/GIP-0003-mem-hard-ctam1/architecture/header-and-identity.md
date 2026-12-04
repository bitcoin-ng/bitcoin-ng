# The header and the block identity

## Layout

The header is 119 bytes, all integers little-endian, with the nonce first (`CBlockHeader` in
`src/primitives/block.h`):

| Offset | Size | Field | Meaning |
| --- | --- | --- | --- |
| 0 | 4 | `nNonce` | the nonce |
| 4 | 4 | `nVersion` | version |
| 8 | 32 | `hashPrevBlock` | the parent's hash, which is its digest |
| 40 | 32 | `hashMerkleRoot` | transactions |
| 72 | 32 | `hashHistoryMMRRoot` | history commitment; carried, unused by the server |
| 104 | 4 | `nTime` | timestamp |
| 108 | 4 | `nBits` | energy: the proof-of-work target |
| 112 | 2 | `nMajorWorkCtxSize` | memory: the context is $2^{n}$ bits, 27 to 63 |
| 114 | 1 | `nMinorWorkRounds` | CTA-XOR injections per pass; a consensus constant, 16 |
| 115 | 4 | `nHeight` | the block's height, genesis 0 |

The two dials both sit in the header, so the difficulty a block was mined under is fully fixed
by its own bytes.

## Why the nonce is first

Mining should cost reads of the parent's state for every nonce tried. CTA-SHA256 calls CTA-XOR
after evenly spaced compression rounds. With the nonce last, it entered in the second compression,
and 19 of the 48 CTA-XOR calls ran before it: the same for every nonce, so a miner could compute
them once and reuse them. With the nonce in the first message word, every call depends on it.

ctam's `doc/proposals/CTAM-0010/README.md` is the record of that change.

## The id is the digest

A block has one hash. It is the CTA-SHA256 digest of its header, applied twice through one
CTA-XOR, against the context its parent left. That same 32-byte value is:

- the proof of work, compared against `nBits` as a little-endian integer;
- the block id, under which the node keys its block index;
- `hashPrevBlock` in every child.

The id cannot be computed from the header bytes alone. Without the parent's context there is no
hash. The same header bytes on two different parents would be two blocks. The double SHA-256 of
the header bytes still exists inside the node as a lookup key for headers it has already seen. It
names no block.

The node therefore learns a block's id only from the CTAM server. A mined header comes back from
`POST /mine` with its hash, and a received one from `POST /blocks/connect`. The node then hands the
block to its own processing with the hash already known, so nothing is hashed twice.

## Who checks what

| Field | BNG checks | The server checks |
| --- | --- | --- |
| `nBits` | equals the expected value (`bad-diffbits`) | the digest meets it (`bad-pow`) |
| `nMajorWorkCtxSize` | equals the expected value (`bad-ctam-major`) | equals the parent's, or one away at an epoch boundary (`bad-width`) |
| `nMinorWorkRounds` | is 16 (`bad-minor-work-rounds`) | uses it as the injection count |
| `nHeight` | equals the parent's height plus one (`bad-height`) | the same (`bad-height`) |
| `hashPrevBlock` | the parent is in the block index | the parent is connected (`parent-not-connected`) |

BNG runs its own checks first and calls the server only for a header that has passed them. A
`bad-width` or `bad-height` from the server is therefore not a verdict on the header. It means
the two sides disagree, and the node treats it as "cannot tell".

## Identity of the network

The state before genesis, $B_0$, is a fixed 16 MiB blob whose SHA-256 is pinned in the chain
parameters as `ctam_resize_seed_blob_sha256`, with `ctam_init_b0_with_random_blob_seed = true` on
every network. Genesis is hashed against that blob, so a server holding another blob would derive
other ids from the same headers. At startup the node compares the network identity $I_0$ it
derives from its parameters with the one the server reports as `network_s0_hash` on `GET /info`,
and refuses to start on a mismatch. [State identity and recompute](state-identity-and-recompute.md)
defines $I_0$ and the identities of later base states.
