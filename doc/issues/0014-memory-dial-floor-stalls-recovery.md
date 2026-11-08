# 0014 — A memory dial at its floor stalls difficulty recovery

Status: backlog; a consensus change
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)

At the smallest memory size the memory dial cannot step down, so its retarget
boundary adjusts nothing and the energy dial is not consulted either. On a
chain that runs slow, recovery can take years.

## Candidate fix

Hand a pinned dial's boundary to the other dial.

## Done when

A chain whose memory dial sits at its floor recovers its block rate at the
next boundary, and a test shows it.
