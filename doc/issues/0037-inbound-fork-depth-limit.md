# 0037 — Ignore a deep fork from an inbound peer

Status: backlog
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [issue 0004](0004-low-work-header-prefilter.md),
[issue 0017](0017-bound-header-presync.md),
[a running node repairs at most two epochs](../gip/GIP-0003-mem-hard-ctam1/architecture/node-and-server.md#a-running-node-repairs-at-most-two-epochs)

## The idea

A header's difficulty comes from its parent, so headers that are cheap to
mine exist only at old fork points. A peer that forks far behind the tip can
make the node spend CTAM work, and the CTAM server keep blocks, for a chain
the node will not use.

Proposed 2026-12-27, as local policy and not a consensus rule: a node that
has left initial block download ignores, without punishing, a header chain
from an inbound peer that forks more than two epochs behind its tip. Two
epochs is the depth a running node already repairs on its CTAM server
(`CTAM_REPAIR_MAX_EPOCHS`). An outbound peer may still deliver a fork of any
depth, so the node can always reach the chain with the most work.

## Open

- How a deep fork spreads under the policy. A node takes it only from a peer
  it dialed, so the fork travels from a node to the nodes that dialed it, and
  a miner that accepts no inbound connections cannot deliver one at all. This
  is not finality, since no chain is refused for good, but it is a step
  towards it and has to be accepted as such or weakened.
- Whether a manual or `noban` peer counts as outbound here.
- Whether the depth is measured from the active tip or from the best header.
- Whether only one peer at a time may put the node through a presync.

## Steps

1. Settle the open points with the presync design of issue 0004.
2. Apply the limit where a headers batch is first attached to the index
   (`ProcessHeadersMessage`, `src/net_processing.cpp`).
3. Test: an inbound peer's fork three epochs deep is ignored and the peer is
   kept; the same fork from an outbound peer is processed.

## Done when

The test passes, and the policy is described in the GIP's architecture
documents.
