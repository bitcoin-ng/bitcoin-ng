# 0017 — Bound what a peer can make the node do during header presync

Status: backlog
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [0004](0004-low-work-header-prefilter.md)

During presync the memory dial is not constrained, and presync discards the
data needed to derive the real difficulty schedule. A peer can claim header
chains the node cannot cheaply check.

## Done when

Presync bounds the memory dial, and a test shows a peer's header chain refused
when it breaks the bound.
