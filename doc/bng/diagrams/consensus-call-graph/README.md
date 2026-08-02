# Consensus call graph — a code map

A walkthrough of what a BNG node actually *calls*, from a byte off a socket to a
block index entry and a tip change. Written to be read next to an editor: every
station names a real function, and the snippets are copied from the tree, not
paraphrased.

Reading order:

| # | File | Question it answers |
|---|------|---------------------|
| 1 | [01-headers-path.md](01-headers-path.md) | What happens between `HEADERS` arriving and `AddToBlockIndex()`? |
| 2 | [02-identity-vs-work.md](02-identity-vs-work.md) | Which hash is the block's *name* and which one is its *proof*? |
| 3 | [03-chainwork-and-selection.md](03-chainwork-and-selection.md) | How does the node decide which chain is heaviest, and where does *time* enter? |
| 4 | [04-api-layers.md](04-api-layers.md) | Which functions are pure, which read the index, which talk to CTAM? |
| 5 | [05-core-assumptions-that-broke.md](05-core-assumptions-that-broke.md) | Which Bitcoin Core idioms are now wrong here, and what replaced them? |

## Two layers, two meanings of "branch"

Everything below sits in one of two layers, and confusing them is the main way
this code gets misread:

- **BNG layer** — the block tree. `CBlockIndex`, `CChain`, `nChainWork`,
  `cs_main`. A *branch* here is a fork of the block tree.
- **CTAM layer** — the daemon holding the CTA-SHA256 context. It has a
  **trunk** (committed state, exactly one) and **branches** (disposable
  overlays cloned off the trunk or off each other). A *branch* here is a
  scratch overlay used to replay one header, then deleted or retained as the
  next header's clone source.

A BNG block tree, with a CTAM overlay tree unfolding underneath each block.
Verification only ever creates CTAM branches; only mining or advancing the tip
commits the trunk.

## The spine

Read it on two axes at once. Node colour is the L0..L3 layer of
[04-api-layers.md](04-api-layers.md) — what state the call needs, which is the
axis that says what a failure *means*. The two boxes are the `cs_main` regions:
a brief one around the tuple lookup, and the long one that covers the entire
headers batch, every CTAM round-trip included.

![The consensus spine](00-the-spine.png)

The block-data path (`BLOCK`, `CMPCTBLOCK`) rejoins at `AcceptBlockHeader()`:

```
NetMsgType::BLOCK → ProcessBlock() → ChainstateManager::ProcessNewBlock()
    → CheckBlock()            // context-free; calls CheckBlockHeader()
    → AcceptBlock()
        → AcceptBlockHeader() // ← same station as the headers path
        → CheckBlock() + ContextualCheckBlock()
        → WriteBlock()
    → Chainstate::ActivateBestChain()
        → FindMostWorkChain() → ConnectTip() → ConnectBlock()
```

## The one-line summary

> `nBits`, `nMajorWorkCtxSize`, `nMinorWorkRounds` and `nHeight` in a header off
> the wire are **claims**. Consensus derives its own trusted values from the
> connected parent and checks the claims for equality. The claims are never a
> source of anything.

Every design decision in the graph below is downstream of that sentence.

## Regenerating the diagram

```sh
./build.sh
```

The script delegates to [`build-d2.sh`](../../../ctam/diagrams/build-d2.sh),
which needs `d2` (`brew install d2`, or the `terrastruct/d2:latest` container as
a fallback) and `rsvg-convert` (`brew install librsvg`) to rasterize `.svg` →
`.png`. Both outputs are committed, so the diagram renders in a plain Markdown
viewer without the D2 toolchain installed.

**A `.d2` change without its regenerated `.svg`/`.png` twin is an incomplete
change.** The file declares its own classes rather than importing a shared
palette, so it is readable standalone.
