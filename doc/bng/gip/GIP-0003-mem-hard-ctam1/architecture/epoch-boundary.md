# The epoch boundary

What happens when a chain crosses from one epoch into the next, and how the work divides
between the node and the CTAM server.

## The header carries the switch

There is no resize call. BNG computes the new `nMajorWorkCtxSize` for the first block of an epoch,
from that branch's own history, and writes it into the header. The server reads the width from
the header when the header arrives, either on `POST /blocks/connect` or on `POST /mine`. It does
not judge whether the step was right. It refuses only a width that is neither the parent's nor one
away from it, with `bad-width`, and BNG has already rejected a wrong width as `bad-ctam-major`
before it asks.

So the boundary is not an event the node has to coordinate. It is one more header, and the change
in width travels inside it.

## What the server does at each step

| Step | The server |
| --- | --- |
| 0 | nothing changes; the closing block's state becomes the new base state |
| −1 | drops the upper half of the state |
| +1 | keeps the existing half as it was and fills the added half by sealing |

In every case the epoch opens on a base state at its own width, dumped to disk, and the first
block of the epoch is hashed against it. Overlays of the closed epoch keep their width; a resize
voids nothing that was already connected.

## Sealing on +1

The added memory is not zeros and not a copy. Every added 16 MiB cell is filled with a chain of
plain SHA-256 started from a seed and the cell's index. The seed is the hash of the block six
blocks before the new epoch, at height $1008 \cdot (e+1) - 6$, called the seed block.

Two consequences follow:

- **Nobody can prepare the added memory early.** Its contents are unknown until the seed block is
  mined, about an hour before the boundary.
- **Every node can reproduce it.** The seed is a block every node already has.

Within a cell each hash depends on the one before it. Reading the far end of a cell that was not
stored therefore means redoing up to $2^{19}$ hashes, and that is what keeps the grown state from
being faked with less memory.

The server starts sealing for one size up as soon as it connects a seed block, off its lock and
whether or not the epoch will grow. Its cost therefore falls in the last six blocks of the epoch,
not on the first header of the next one, which normally finds the cells ready. A header that
arrives while sealing is still running waits for it, and one with no sealing started, after a
restart for instance, seals itself. Measured with ctam's `sealrate` example on a 10-core
machine:

| Work | Time |
| --- | --- |
| one 16 MiB cell, $2^{19}$ SHA-256 in sequence | 0.12 s |
| 2 cells in parallel | 0.32 s |
| 4 cells in parallel | 0.17 s |
| 8 cells in parallel | 0.26 s |

A step from 27 to 28 adds one cell, and from 29 to 30 four. The node bounds every CTAM call by
`-ctamtimeoutms`, 5000 ms by default. Even a header that has to wait for sealing reaches that bound
only when hundreds of cells are added at once, around a state of 8 GiB growing to 16 GiB.

## Forks cross the boundary separately

Each fork carries its own width in its own headers. Two forks that cross the same boundary
through different closing blocks can open the new epoch at different widths, and the server holds
both.

Forks that split after the seed block share one seed, so the server seals once for all of them.
A fork that split before the seed block has another seed and gets another sealing. The server
keeps at most one sealing ahead of the boundary, for the seed block it connected last, and seals
any other when that fork's first new-epoch header arrives.

On the node's side this is the same property the retarget rules already had: the work requirement
is fixed by a branch's own boundary block, not by height. Two forks in the same epoch need not
agree on `nBits` or on `nMajorWorkCtxSize`.

## Restart across a boundary

Each epoch-opening block writes the base state it opened on, at its width, together with the seed
of the closing block. After a restart the server reads them back and does not seal again.
