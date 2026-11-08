# 0023 — Check the CTAM server's version before mining

Status: backlog
GIP: [GIP-0006 Pre-Genesis Checks](../gip/GIP-0006-pre-genesis-checks/README.md)
Related: [the node and the CTAM server](../gip/GIP-0003-mem-hard-ctam1/architecture/node-and-server.md)

Details of the contract between the node and the CTAM server that decide
consensus, such as the byte order of the digest fed to the proof-of-work
check, have changed between server releases. A node paired with a server of
the wrong version mines and validates digests the other side rejects, and the
chain stalls with nothing pointing at the cause.

At startup the node compares `network_s0_hash` with the server's
`GET /info`; that checks the seed state, not the version of the contract.

## Requirement

When it connects, the node reads the server's version and refuses to mine,
with an error and not a warning, unless the version is within the compatible
range compiled into the node. Until then, a change on either side that touches
the shared contract lands and ships together with the other, and both
changelogs say so.

## Done when

A node started against a server outside its compatible range refuses to mine
and names the version it found.
