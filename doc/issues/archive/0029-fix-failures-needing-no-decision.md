# 0029 — Fix the failures of the 20:56 run that need no decision

Status: done
GIP: [GIP-0003 on the CTAM server 1.0](../../gip/GIP-0003-mem-hard-ctam1/README.md)
Related: [the run of 2026-11-08 20:56](../../gip/GIP-0003-mem-hard-ctam1/tests/reports/2026-11-08-2056-functional.md),
[issue 0010](../0010-finish-header-identity-change.md),
[issue 0011](../0011-core-log-lines-and-sizes.md), [issue 0012](../0012-mining-basic-bad-height.md)

The run of 20:56 left 24 failures. These ones carry an expectation that a
test or the framework can derive from BNG's own chain or code, without a
decision about how the node should behave:

- **Network selection** (`feature_blocksdir`, `feature_config_args`,
  `wallet_crosschain`). The framework writes the CTAM server's URL into
  `bitcoin.conf`, and these tests rewrite that file afterwards: with
  `initialize_datadir`, with `util.write_config`, or by renaming
  `[regtest]` to another network's section. The node then finds no server
  (`127.0.0.1:8080`) or the regtest server (`CTAM genesis check failed`).
  `TestNode.start` gives the URL on the command line instead, chosen for
  the network the node starts on.
- **`mining_basic`** builds a header from `getblocktemplate` field by field
  and leaves `nHeight` at 0, which the node refuses as `bad-height`.
- **`feature_cltv`, `feature_dersig`**: issue 0011, BNG's log line.
- **`rpc_getblockfrompeer`**: issue 0011, the prune height at BNG's block sizes.
- **`rpc_dumptxoutset`**, **`feature_assumeutxo`**, **`wallet_assumeutxo`**:
  issue 0010, the hashes of the functional chain.

Failures found to need a decision on the way go to
[issue 0032](../0032-test-questions-for-the-user.md).

## Steps

1. Fix each one and run it alone.
2. Run the whole suite once, write its report, and update `causes.md`, the
   tests README and the ChangeLog.
3. Archive this card and the issues it closes.

## Done when

Each test above passes, or the report gives the cause that stops it.
