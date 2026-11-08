# 0005 — `already-mining` makes the node give up the search

Status: todo, decided by the user; to confirm in the mining loop
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [the node and the CTAM server](../gip/GIP-0003-mem-hard-ctam1/architecture/node-and-server.md), `src/node/ctam_miner.cpp`

## The decision

When the server answers `already-mining`, the node gives up the search and
reports the server busy: neither valid nor invalid. One server per node stays
the topology; there is no job API and no second server per node.

## What the code does today

`StatusOf` in `src/node/ctam_miner.cpp` sorts `already-mining`, and
`bad-request`, as "cannot tell", like `bad-height` and `bad-width`.

## Steps

1. Read the mining loop's path for `already-mining` and make it give up the
   search and report the server busy.
2. Count `already-mining` in every functional report. The run of 2026-11-08
   19:11 had none in any test log.

## Done when

The mining loop stops on `already-mining` without marking anything valid or
invalid, and the functional reports count the answer.
