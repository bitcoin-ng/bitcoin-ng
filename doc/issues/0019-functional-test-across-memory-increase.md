# 0019 — A functional test across a memory increase

Status: backlog
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [`../gip/GIP-0003-mem-hard-ctam1/reference-ctam-1.0-behavior.md`](../gip/GIP-0003-mem-hard-ctam1/reference-ctam-1.0-behavior.md) "Behaviours to watch"

The first header after a memory increase is where the contract and consensus
meet. The server seals ahead of the boundary, so that header should normally
find its cells ready. No functional test crosses an epoch boundary with a
memory increase yet.

## Done when

A functional test mines across a +1 boundary and the first header of the
grown epoch is accepted without a timeout.
