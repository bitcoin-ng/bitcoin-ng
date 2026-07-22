# OUC-001 — branch rewinding

Validate blocks received from peers. Original Bitcoin Core would pre-filter such a block just by
`header.nBits` and `GetHash()`. That is not enough for CTAM: `GetHash()` becomes
`GetIdentityHash()`, the usual SHA256, while BNG's proof-of-work is `cta_sha256` and needs the
CTAM server to validate the block. The story goes like this:

a. The node receives a block from a peer over the network. The node checks if the block is
   already in its local chain. If it is, the node ignores the block. If it is not, the node
   requests the block from the peer and adds it to its local chain.

b. The node validates the block by computing the `cta_sha256` hash, aka `GetCtaHash()`.

c. This results in additional orchestration steps, as the hash is stateful and prefix sensitive.
   Hence the node must coordinate with the CTAM server to validate the block on the correct
   previous state `[p-k]`, where `p` is the current block tip / corresponding trunk state and `k`
   is the depth. All interaction and mutations on CTAM are done via branches. To get the correct
   CTAM branch, we need to:

   i.   Create a new branch on the CTAM server, based on the current block tip / corresponding
        trunk state `[p]`.
   ii.  Rewind the CTA branch state to `[p-k]` height.
   iii. Compute the `cta_sha256` hash, aka `GetCtaHash()`, on CTA branch `[p-k]` by sending the
        block header as argument.
   iv.  If the hash is correct and we accept the block, then pop-commit the branch to the trunk.
        Otherwise, reject the block and discard the branch.

## Snag against the API as currently documented

There is no branch-scoped rewind. `POST /admin/trunk/rewind` moves the *trunk*, within bounded
history and never through height 0; the documented branch calls are `POST /branches`, `/clone`,
`/cxor`, `/commit`, and a new branch always forks from the current trunk generation. So step
(ii) has nothing behind it.

This is exactly bug B2 in [`broken_tests.md`](../../../../broken_tests.md) -> update API to
version 0.4.0. The server side already implements it; this is waiting on the new API doc.

## See also

- [`../../ctam-branches-vs-trunk.md`](../../ctam-branches-vs-trunk.md) — the layered model
- [`tests.md`](tests.md) — coverage and current status
- [`../OUC-002-branch-fast-forward/README.md`](../OUC-002-branch-fast-forward/README.md) — the
  forward counterpart
