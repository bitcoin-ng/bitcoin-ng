# 0006 — Read the context route's `header_hex`

Status: backlog; the node has no caller for it yet
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: ctam's `doc/api/README.md`, `GET /blocks/{hash}/context`

ctam's `47d1130` added `header_hex` to `GET /blocks/{hash}/context`. The
client does not read it. Take it up when a caller needs the header the server
connected.

## Done when

The client reads `header_hex` for a caller that uses it.
