# Admin

Operations that run the server, as opposed to mining or connecting. None of
them returns state bits.

## POST /admin/reset

Forget every connected block, then load every snapshot on disk again, and
genesis.

```json
{}
```

Response `200`, counted as [`GET /blocks`](blocks.md#get-blocks) counts:

```json
{"blocks": 3, "branches": 1}
```

After a reset the server is as it was at startup: every block on disk is
connected again, and genesis is connected from the header the server was
started with if the disk did not hold it. A block that was never written, or
whose snapshot is gone, is no longer connected: asking about it answers 404,
and connecting the same header again gives the same hash and context. A
reset deletes no snapshot; a clean server is a server on an empty directory,
or one without a data directory, which comes back with genesis alone.

## Persistence

Persistence is through snapshots (ctam's `doc/wiki/snapshot.hmd`), and it is internal
to the server: snapshots exist so that a restart loads blocks back instead of
hashing their headers again. Nothing on disk is served, and a client never
needs to know what is there. A client that asks about a block the server does
not hold is told 404 and connects it again, which is always possible from the
headers it has.

**Writing.** Every block is written after it connects, by one writer thread
in the order the blocks were connected, so a child's snapshot never precedes
its parent's and the connect answers `201` without waiting for the disk. A
block is queryable as soon as it is in memory; a client that restarts the
server right after a `201` may find the block missing and connects it again,
as it does for any lineage the server lacks. A failed write is logged with
its path and the block's hash, and is not an error on the route: a restart
reconnects whatever the disk lacks. A reset drains the writer before it
reads the disk back. Each block is written as its small delta $s_i$,
with the block's hash, parent, height, seed and header beside it. When a big
period completes, its big delta $s_k$ is written. The block that closes
epoch $e - 1$, at slot $(e - 1, 6, 143)$, cuts the base state $B_e$ its
children open on; the first block of epoch $e$ writes it as $S_e$, at the
width that block declared, with the closing block's hash and seed, where the
first CTA-XOR of epoch $e$ starts. Each branch that crosses the boundary has
its own $S_e$, so two children of one closing block at two widths write two
dumps under two branch folders. Genesis is written like any block; $B_0$, the
state before it, is the blob and is not written.

**Loading.** At startup and on reset, every epoch's folder is read in order:
the dump first, then each branch's small deltas in order of their addresses.
A block whose small delta is on disk is connected again from it, without
hashing. The dump is used only when its closing block is not already back
from the deltas: then that block is connected with $B_e$ as its context and
an empty journal below it, and the blocks of the epoch before are not known.

**On disk.** The layout is the one the snapshot (ctam's `doc/wiki/snapshot.hmd`)
card settles: epoch, branch, big period, block, with the cell index as the
file name. `e<e>/branches.json` names the block each branch index forked
from; `e<e>/b<branch>/S/` holds $S_e$ as one segment file per cell,
`0000.bin` onward, with a `meta.json`; `e<e>/b<branch>/k<k>/D/<cell>.bin` is
$s_k$ and `e<e>/b<branch>/k<k>/l<l>/<cell>.bin` is $s_i$, each file the
sorted offsets inside that cell as little-endian 32-bit integers, with a
`meta.json` beside the small delta. A delta writes one file per cell it
touches and none for a cell it does not; a cell is $2^{27}$ bits, 16 MiB, so
at the floor width every file is `0000.bin`. Readers order files by the
number in the name. Every folder is written beside its final name and moved
into place, so a crash leaves no half-written snapshot. Branch indices count
up from 0 and are not reused; the maximum number kept is open in
branch (ctam's `doc/wiki/branch.hmd`).

**Across a resize.** Where $n$ is unchanged, $B_e$ is the plain fold
$B_{e-1} \oplus P_6$, so the closing block's own context is $B_e$ too. Where
the first block of epoch $e$ declares $n - 1$, $S_e$ is the lower half of that
fold; where it declares $n + 1$, the fold followed by the sealed cells
(sealing, ctam's `doc/wiki/memory-sealing.hmd`). A dump
is loaded back at the width its `meta.json` says, so a restart maps the
resized state instead of building it again.
