# Epochs and the two dials

Two clocks decide when difficulty moves. They are easy to conflate, and they are not the same
thing.

## The epoch counts heights

An **epoch** is $N$ blocks, $N = 1008$, about one week at ten minutes a block. Epoch $e$ starts at
height $N e$. `nPowTargetTimespan` is one week and `nPowTargetSpacing` ten minutes, so
`DifficultyAdjustmentInterval()` is 1008 on mainnet, testnet, testnet4, signet and regtest
(`src/kernel/chainparams.cpp`). Only a regtest run with `-test=epochblocks=N` has another $N$; see
[Regtest](#regtest).

The epoch is also ctam's outermost period. Inside it ctam keeps seven big periods of 144 blocks,
and at its start a base state $B_e$ dumped whole to disk. Every other object ctam keeps is a
difference measured from that dump. ctam has no period longer than an epoch, and it serves both
lengths on `GET /info` as `epoch_blocks` and `big_period_blocks`. The network identity does not
cover them, so the node checks `epoch_blocks` at startup against `DifficultyAdjustmentInterval()`
and refuses to start on a mismatch (`CheckCtamEpoch` in `src/node/ctam_sync.cpp`). The big period
is ctam's alone and the node never reads it.

The two sides now agree on one boundary: the height at which BNG may retarget is the height at
which ctam cuts a base state. The retarget boundary and the place where the context may change
width are the same block.

## The adjustment week counts time

Which dial may move at a boundary is decided by time, not height:

```text
week_index = (parent_mtp - dual_pow_epoch) / dual_pow_week_seconds
even → energy: nBits may move, nMajorWorkCtxSize carries forward
odd  → memory: nMajorWorkCtxSize may move, nBits carries forward
```

`parent_mtp` is the parent's median time past, so a miner cannot pick its week by its own
timestamp. `dual_pow_epoch` is each network's genesis time, and a parent at or before it counts as
week one, which adjusts energy (`GetDualPowAdjustment` in `src/pow.cpp`).

The dial whose week it is not stays frozen at a boundary too. Energy is frozen for the whole of a
memory week, including the per-block minimum-difficulty rule of the test networks.

## Where the two clocks meet

While blocks arrive on schedule, each epoch is one adjustment week, and the dials take turns:
energy, memory, energy. A width change can then land only on every second epoch boundary.

Off schedule the two drift apart, because one counts blocks and the other counts seconds:

- **Fast blocks:** several epochs fit in one week, and the same dial moves at each of their
  boundaries, bounded each time.
- **Slow blocks:** a week passes with no boundary in it, and neither dial moves.

ctam does not see any of this. It checks only that a header's `nMajorWorkCtxSize` equals its
parent's, or differs by one where the parent closes an epoch. Which dial's week it is, and whether
the step was due, is BNG's consensus alone.

## The memory dial

`GetNextCtamMajor` moves `nMajorWorkCtxSize` only when three things hold: the block opens an
epoch, retargeting is on, and the parent's week is a memory week. It measures the epoch's
timespan, clamps it to a quarter and four times the target, and steps:

| Blocks arrived | Step | Context |
| --- | --- | --- |
| at least twice too fast | +1 | doubles |
| within a factor of two | 0 | unchanged |
| at least twice too slow | −1 | halves |

The result is clamped to 27 at the bottom and 63 at the top. Integer arithmetic only.

Because the field is an exponent, one step doubles or halves the memory a miner must hold, and
with it the size of every state ctam keeps on that branch. A step also excludes the miners who
cannot hold the new size, which is why the step is capped at one.

## Regtest

Regtest keeps the full 1008-block epoch by default. It is fast because any nonce meets its
`powLimit`, not because its periods are short. Retargeting is off by default (`fPowNoRetargeting`), so neither
dial moves and the context stays at $2^{27}$ bits for the whole chain. A test reaches a width
change only by turning retargeting on with `-test=powretargeting` and mining past a boundary at a
pace that triggers the memory step.

A test that crosses boundaries shortens the epoch with `-test=epochblocks=N`, which sets
`nPowTargetTimespan` and `dual_pow_week_seconds` to $N \times 600$ s. Its CTAM server runs with
`--epoch N --big-period 6`; 6 has the prime factors 3 and 2 of mainnet's 144, so the server folds
its states in the same shape. The tests use $N = 24$, four big periods of six blocks.

$N$ is refused below 12: the median time past of a boundary's parent spans eleven blocks, and the
dials alternate once per epoch only while that window lies inside one epoch. It is refused above
1008, the epoch of every other network.
