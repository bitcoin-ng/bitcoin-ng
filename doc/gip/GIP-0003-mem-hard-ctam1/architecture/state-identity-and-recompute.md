# State identity and recompute

**Status**: accepted, not implemented. Today's CTAM server reports an identity for epoch 0 only,
under the name `network_s0_hash` and in an older encoding. The work is
[issue 0033](../../../issues/0033-state-identity-and-recompute.md).

A chain is reproducible: start from the network's first state, hash every header in order, and the
same ids and the same states come out, however many blocks later. This page names the values that
claim makes, and adds the one mode in which the CTAM server checks it instead of trusting its disk.

## The names

| Symbol | Is | Form |
| --- | --- | --- |
| $B_e$ | the base state of epoch $e$: the state just before block $i_0(e) = 1008 \times e$ | $2^{n}$ bits |
| $S_e$ | that base state on disk, `e<e>/b<branch>/S/`; $S_e = B_e$ | segment files |
| $I_e$ | the identity of $B_e$ | 32 bytes, tagged SHA-256 |
| block id | the CTA-SHA256 digest of a header against the state its parent left | 32 bytes |

$B$, $S$ and the indices are ctam's notation (ctam's `doc/wiki/notation.hmd`). $I$ is new there and
free. Like $S_e$, $I_e$ is indexed by the epoch, not by a height.

$S$ names a snapshot and nothing else: $S_0$ is $B_0$ on disk, the blob itself. An identity is a
hash, not a state and not a file, so it has its own letter. **$I_0$ is the network identity.**

Two more terms, used below:

- **The last block of an epoch** is block $1008 \times e - 1$ for epoch $e - 1$. It is the parent of
  the first block of epoch $e$, and the state it leaves is $B_e$. ctam's wiki calls it the closing
  block.
- **A block's window seed** is where its child's hash starts reading. CTA-XOR takes its input bit
  by bit and reads the cell addressed by the previous $n$ bits, its window. The window a block's
  hash ends on is the one its child's hash starts from (`Cxor` in ctam's `src/cxor.rs`). A child
  therefore needs two things of its parent: the state and the window seed.

## $I_e$: the identity of a base state

**Block ids do not prove states.** CTA-XOR reads some addresses of the parent's state, not all of
them. Two states that differ only in cells no hash read give the same ids, so a matching tip id says
the stored chain hashes the same, not that every stored state is right. A corrupt cell that no
block has read yet changes no id until a later block reads it.

$I_e$ covers the whole state, and everything else the first block of epoch $e$ is hashed against:

$$ I_e = \mathrm{TaggedHash}(\texttt{"BNG/CTAM/I/1"},\;
         \mathrm{u64le}(e) \,\|\, \mathrm{u64le}(n_e) \,\|\, \mathrm{SHA256}(B_e)
         \,\|\, h_{\mathrm{last}} \,\|\, \mathrm{u64le}(w_{\mathrm{last}})) $$

| Input | Is | In epoch 0 |
| --- | --- | --- |
| $e$ | the epoch | 0 |
| $n_e$ | the width epoch $e$ opens at | 27, the floor |
| $\mathrm{SHA256}(B_e)$ | the digest of the whole base state | the digest of the seed blob |
| $h_{\mathrm{last}}$ | the id of the last block of epoch $e - 1$, in the digest's byte order | 32 zero bytes |
| $w_{\mathrm{last}}$ | the window seed that block left | 0 |

TaggedHash is BIP-340's, $\mathrm{SHA256}(\mathrm{SHA256}(tag) \,\|\, \mathrm{SHA256}(tag) \,\|\, msg)$.
$I_e$ is plain SHA-256, not CTA-SHA256: no state is read to compute it.

$h_{\mathrm{last}}$ makes $I_e$ name one fork, because two forks reach epoch $e$ through two last
blocks. $n_e$ separates the two base states one last block can open, a step up and a step down.

### $I_0$: the network identity

Epoch 0 has no epoch before it, and takes the values the CTAM server already gives the parent of
genesis: the id of 32 zero bytes that genesis's own header names as its previous block, and a
window that has read nothing (`ZERO_HASH` and `origin_seed` in ctam's `src/machine.rs`). So $I_0$
is the formula at $e = 0$, with no case of its own. With the shipped blob, whose SHA-256 is
`b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1`, $I_0$ is
`c6ac561af79eadb8811a99ee7d330b2d05d400092d9ee9fc3042c3a9f2498490`.

Every input of $I_0$ is a constant of the network, so the node computes it from chain parameters
before it connects, and the CTAM server computes it from the bytes of the blob it loaded (ctam's
`src/identity.rs`). `GET /info` reports it as `network_i0`. The node refuses to start when the two
differ. The node does not report its own value to the server, and the server refuses no client.

### When the server computes it

For $e > 0$, when epoch $e$ opens: the last block of epoch $e - 1$ is connected, and its first
child declares the width $n_e$, which may be one step from its parent's. That is the moment the
server writes $S_e$, and it writes $I_e$ into $S_e$'s `meta.json` with it. Before the child, the
width is not known.

That is one SHA-256 over $2^{n_e}$ bits per epoch, per fork and per width. The cost at large widths
has not been measured.

$I_e$ is also the state identity that question 8 of
[issue 0032](../../../issues/0032-test-questions-for-the-user.md) asks about: comparable across
servers and across a rebuild, which the snapshot files themselves are not once they are written
again.

## Where a block stands

`GET /blocks/{hash}/context` reports everything that fixes the state a block leaves and what a
child of it is hashed against:

| Field | Is |
| --- | --- |
| `hash` | the block id |
| `nHeight`, `composite_index` | the height, and the same height as $(e, k, l)$ |
| `n` | the width of the state the block leaves |
| `seed` | the block's window seed |
| `epoch_identity` | $I_e$ of the epoch the block is in |

`epoch_identity` fixes the base state, the block id fixes the path from it, and `n` and `seed` are
what the next hash starts from. Two servers that answer alike for a block hash any child header
alike, and neither disk is read to find out.

A reported value is only as good as how the server came by it. After a load, `epoch_identity` and
`seed` are read back from `meta.json`; after a recompute they are derived. `GET /info` says which,
as `recomputed`.

## Forks

$I_0$ names no fork: it is computed before any block exists. For $I_e$ the question is what
separates two forks that reach the same epoch, and the epoch number does not.

- **The index $(e, k, l)$ is the height, split.** `Periods::address()` in ctam's `src/address.rs`
  derives it from the height and nothing else, so two competing blocks at one height have the same
  index. `GET /blocks/{hash}/context` reports it as `composite_index` beside the hash.
- **The block id separates forks.** Every query the node makes is by block id; none is by index.
- **The branch index is a place on disk, not a name.** In `e<e>/b<branch>/`, `<branch>` is a
  counter: the first child of a tip keeps its parent's number and a second child takes the next
  free one (`anchor_journal_and_branch()` in ctam's `src/machine.rs`), with the block each number
  forked from recorded in `e<e>/branches.json`. The numbers follow the order in which a server saw
  the forks, so two servers holding the same forks may number them differently. No route reports
  the number.
- **The base state is already per fork.** The last block of an epoch holds $B_{e+1}$ under its own
  id, and the first block of the next epoch writes it as $S_{e+1}$ with that last block's id,
  window seed and header in `meta.json`. At an epoch boundary the server accepts a child one width
  step up or down, so one last block can open two base states of two widths.

So $I_e$ names a fork by the id of the last block and the width, never by the branch index, and it
adds what `meta.json` lacks: a hash of the state itself. Two forks that part inside one epoch share
$I_e$, as they share $B_e$; their block ids tell them apart.

## Recompute

There are two ways for the CTAM server to bring its stored chain back into memory.

- **Load** trusts the disk. For every snapshot, the stored id, delta and window seed are connected as read
  (`load()` in ctam's `src/machine.rs`). Nothing is hashed, genesis included: when genesis is among
  the snapshots, a reset does not hash it again. This is how the server starts today and stays the
  default.
- **Recompute** trusts only $B_0$, which $I_0$ checks, and the stored headers. Every block's digest,
  delta and window seed are derived again from its header and the recomputed parent, and the derived
  values, not the stored ones, carry on to the next block.

Recompute, in load order:

1. Take $B_0$ from `--blob`, compute $I_0$ from its bytes.
2. Hash genesis from `--genesis-header` against $B_0$, whether or not it is on disk.
3. For each stored block: hash its header against the recomputed parent state, and compare the
   digest with the id in its `meta.json`, the delta with $s_i$ and the window seed with the stored one.
   A $+1$ resize seals again as hashing does.
4. Each time an epoch opens: compute $I_e$ from the rebuilt $B_e$ and compare it with the one in
   $S_e$'s `meta.json`. The existing check that each big delta is the fold of its small deltas
   stays.

The first difference stops it. The server names the snapshot file, the block, and both values, and
refuses to start, or `POST /admin/reset` answers with the error. It never serves the chain around a
difference, as it already refuses to serve one around a gap.

### How it is asked for

- `ctam --recompute` at start.
- `POST /admin/reset` with `{"recompute": true}`. A reset already reloads from disk; this makes the
  reload a recompute.

On the node, `-ctamverifychain` sends `{"recompute": true}` with the reset it already makes. Its
help text, which says it re-proves every block, then holds against a server that keeps its state,
and the startup genesis check compares a value the server computed rather than one it read back.

### Cost

Recompute hashes every block, the same work as a replay against a server started without its
state, but inside the server, without a REST round trip per block and without the node. It has not
been measured; the 5040-block chain of `feature_dual_pow.py` is the first measurement to take.

## What each check catches

| Damage on disk | Load | Recompute |
| --- | --- | --- |
| a block id in a `meta.json` | reports the wrong id | digest differs at that block |
| a byte of a small delta $s_i$ | serves a wrong state; ids diverge once a later block reads the byte | delta differs at that block |
| a cell of $S_e$ that no block read | serves a wrong state; every id unchanged | $I_e$ differs at that epoch |

The last row is the one only a state identity catches. These three are the tests: damage the store,
start once with load and once with recompute, and assert what each reports.

