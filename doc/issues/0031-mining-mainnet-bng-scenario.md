# 0031 — A BNG mainnet scenario for `mining_mainnet.py`

Status: blocked
GIP: [GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [`../gip/GIP-0003-mem-hard-ctam1/tests/causes.md`](../gip/GIP-0003-mem-hard-ctam1/tests/causes.md) (`mainnet-scenario-is-bitcoins`)

`mining_mainnet.py` replays a 2016-block alternate mainnet chain
(`data/mainnet_alt.json`) mined against Bitcoin's genesis, with Bitcoin's
`0x1d00ffff` difficulty and 2016-block retarget. The node refuses its first
block with `bad-diffbits`. BNG's mainnet has its own genesis, `powLimit`
`0x1f00ffff`, a 1008-block epoch and two dials, so the data cannot simply be
regenerated: the scenario itself is Bitcoin's.

Analysed 2026-11-08, the data fails five checks in order: `bad-diffbits`
(genesis `0x1f00ffff`), `bad-height` (`nHeight` unset), `time-too-old`
(2009 timestamps before BNG's genesis time), every nonce (solved for SHA256d,
not CTA-SHA256 over the parent's context), and mainnet's refusal of
`setmocktime`. BNG's analogues: a 1008-block interval
(`src/consensus/params.h:166`), energy retargets only in even weeks from
`dual_pow_epoch` (`src/pow.cpp:53-75`), clamped to a quarter and four times
the timespan (`src/pow.cpp:148-152`); memory steps only in odd weeks
(`src/pow.cpp:108-140`). The questions are question 12 of
[issue 0032](0032-test-questions-for-the-user.md).

The test comes from Bitcoin Core PR #31583, which added `target` to the block
and chain RPCs and a `next` object to `getmininginfo`; the alternate chain
exists to make `next` differ from the tip at a retarget. Decided 2026-11-08:
`getmininginfo` reports the next `nMajorWorkCtxSize` the way it reports the
next `nBits`, as `major_work_ctx_size`, the name `getblocktemplate` already
uses. `NextEmptyBlockIndex` (`src/rpc/server_util.cpp:137-149`) fills only
`nBits` today.

## Blocked

Decided 2026-12-27: the chain is not mined now. [GIP-0011](../gip/GIP-0011-genesis-state-utxo-import/README.md)
changes mainnet's genesis and puts the import blocks directly above it, and
[GIP-0012](../gip/GIP-0012-post-quantum-signatures/README.md) changes the
outputs a block can pay to, so a chain mined before them is discarded.
`mining_mainnet.py` skips unless run with `--generate`. Enabling it again is
a check of [GIP-0006](../gip/GIP-0006-pre-genesis-checks/README.md): mine the
chain on the final genesis, remove the skip, and run the assertions.

## Steps

1. Write a generator that mines the chain answered in question 12 of
   [issue 0032](0032-test-questions-for-the-user.md): energy at 1008 with
   the smallest raise, memory +1 at 2016, dates as offsets from the genesis
   time read from the chain parameters.
2. Fill `nMajorWorkCtxSize` in `NextEmptyBlockIndex` from
   `GetNextCtamMajor`, and report it in `getmininginfo`'s `next` as
   `major_work_ctx_size`.
3. Mine that chain against a CTAM server for mainnet and store it as the
   test's data.
4. Rewrite the assertions from the mined chain.

## Done when

`mining_mainnet.py` passes on a BNG chain.

## Progress

Done 2026-12-04:

- `NextEmptyBlockIndex` (`src/rpc/server_util.cpp`) takes the whole work
  requirement from `GetNextWorkRequirements`, which calls `GetNextCtamMajor`.
  `getmininginfo`'s `next` reports it as `major_work_ctx_size`, with RPC help,
  and `mining_basic.py` checks it (27 on regtest).
- `mining_mainnet.py` is rewritten for the schedule in question 12. Blocks
  1..1006 are 600 s apart and block 1007 lands at week minus 5 s, which
  raises `nBits` at 1008 from `0x1f00ffff` to `0x1f00fffe`. Blocks 1008..2016
  start at week plus 600 s and are 300 s apart, so `nMajorWorkCtxSize` goes
  from 27 to 28 at 2016. The data file stores `time_offsets` from the genesis
  block's time, and `nonces`. `--generate` mines the chain on `--miners`
  parallel mainnet CTAM servers and writes the file. The method is in
  `test/functional/data/README.md`.

Not done:

- The chain is not mined, and `data/mainnet_alt.json` still holds Bitcoin's
  chain, so `mining_mainnet.py` skips. One release `ctam` server hashes
  about 1450 headers a second (measured 2026-12-04), and a block at
  `0x1f00ffff` takes about 65 000 tries, so the chain costs about
  25 CPU-hours. The user decides when to run it.
- The test's assertions have not run against a mined chain.
