# 0034 — Let regtest set its epoch length, and check it against the CTAM server

Status: done, BNG 464e0f20f9 and ctam 918e3cf
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [epochs and the two dials](../gip/GIP-0003-mem-hard-ctam1/architecture/epochs-and-dials.md),
ctam's `--epoch` and `--big-period` on ctam's own board

`feature_dual_pow.py` crosses five epoch boundaries, about 5040 blocks at the 1008-block epoch, so
it runs only in the extended list. Nothing in regtest lets a test shorten the epoch, and the node
never compares its retarget interval with the CTAM server's `epoch_blocks`: a server on another
epoch is found only when it refuses the first memory step.

## Steps

The node:

1. `-test=epochblocks=N` sets regtest's `nPowTargetTimespan` and `dual_pow_week_seconds` to
   $N \times 600$ s, read in `ReadRegTestArgs`; refuse $N < 12$ and $N > 1008$.
2. At startup, beside the identity and genesis checks, refuse a CTAM server whose `epoch_blocks` is
   not `DifficultyAdjustmentInterval()`, on every network.
3. Unit tests: the option accepted, refused out of range, ignored on other networks; the check.

The framework:

1. A test's `epoch_blocks` attribute gives each node `-test=epochblocks=N` and starts its server
   through `test/ctam/ctam_server_bootstrap.py` with `--epoch N --big-period 6`.
2. `feature_dual_pow.py --epochblocks=N` scales its boundaries from N. The default list runs it at
   24; the 1008 run stays in the extended list.

## Done when

`feature_dual_pow.py --epochblocks=24` passes in the default list, the 1008 run still passes, a node
refuses a server on another epoch with both lengths in the message, and the functional suite is
otherwise unchanged.
