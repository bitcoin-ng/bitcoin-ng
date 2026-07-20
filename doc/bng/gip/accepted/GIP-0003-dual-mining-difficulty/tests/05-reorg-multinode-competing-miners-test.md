# Reorg scenario 5 — two real nodes, two real CTAM daemons, a real network reorg

## Status: blocked on a test-harness prerequisite

Scenarios 1–4 build competing branches on a single node via `submitblock`/`invalidateblock`/
`reconsiderblock`. That's the right tool for isolating consensus logic, but it never exercises an
actual p2p reorg: two independently mining nodes, each with its own CTAM daemon, disagreeing and
then reconciling. README.md lists exactly this as target coverage ("reorg tests where competing
branches cross a week boundary differently") and it doesn't exist yet.

It is **not implementable today**. The decision on record is one CTAM daemon per node, never
shared, specifically to avoid daemon-side concurrency between nodes. But
[`ctam_mining_flows.py`](../../../../../../test/functional/ctam_mining_flows.py) currently spawns
`num_nodes = 3` nodes that all share one `CTAM_URL` (`127.0.0.1:8080`,
[`ctam_mining_flows.py:106-115`](../../../../../../test/functional/ctam_mining_flows.py#L106-L115)).
[`pow-retarget-diff-tests.md`](../pow-retarget-diff-tests.md) §7 open question 5 records this
exact gap: *"Not yet implemented: `ctam_mining_flows.py` still spawns 3 nodes against one shared
daemon URL; needs per-node port allocation before any multi-node divergent-mining test (e.g. a
reorg test where two nodes mine competing branches) can be written."*

**Prerequisite for this scenario:** give each test node its own CTAM daemon instance/port before
attempting the test below. That is harness work, not a GIP-0003 consensus change, but it gates
this file.

## Setup (once unblocked)

```text
node0 (own CTAM daemon, port P0)         node1 (own CTAM daemon, port P1)
        │                                         │
        └──────────── disconnected ───────────────┘

node0 mines branch A across a week boundary with cadence X
node1 mines branch B across the SAME nominal boundary with cadence Y
        (X, Y chosen so week parity diverges, as in scenario 1)

        └──────────── connect_nodes(node0, node1) ─────────────┘
                              │
                    p2p header+block sync
                              │
              the shorter-work side reorgs onto the other
```

## Pseudocode

```python
class ReorgMultiNodeCompetingMinersTest(BitcoinTestFramework):
    def set_test_params(self):
        self.num_nodes = 2
        self.setup_clean_chain = True
        self.extra_args = [
            self.ctam_node_args(ctam_url=CTAM_URL_NODE0),
            self.ctam_node_args(ctam_url=CTAM_URL_NODE1),
        ]

    def run_test(self):
        node0, node1 = self.nodes
        self.disconnect_nodes(0, 1)   # mine independently

        # node0: branch A, cadence chosen for an energy-week boundary.
        self.advance_to_week(node0, "energy")
        self.mine_period(node0, INTERVAL, SPACING)
        a_tip, a_bits, a_ctx = node0.getbestblockhash(), self.energy_target(node0), self.ctx_size(node0)

        # node1: branch B, same nominal boundary, memory-week cadence instead.
        self.advance_to_week(node1, "memory")
        self.mine_period(node1, INTERVAL, SPACING)
        b_tip, b_bits, b_ctx = node1.getbestblockhash(), self.energy_target(node1), self.ctx_size(node1)

        # Give node1's branch one extra block so it wins on reconnect.
        self.mine_n_blocks(node1, on_top_of=b_tip, n=1)

        self.connect_nodes(0, 1)
        self.sync_blocks([node0, node1])

        # Loser (node0) must reorg onto the winner's branch.
        assert_equal(node0.getbestblockhash(), node1.getbestblockhash())
        assert_equal(self.energy_target(node0), b_bits)
        assert_equal(self.ctx_size(node0), b_ctx)

        # node0's own CTAM daemon must have resynced to the winning branch's
        # ctx requirement -- this is where the two-daemon setup actually
        # matters; a single shared daemon could paper over a resync bug.
        assert_equal(self.ctam_daemon_context_size(node0), b_ctx)
```

## What this catches

- Everything scenarios 1–4 catch, but under the real conditions where the two branches were never
  both resident in one node's validation state at the same time before the reorg — no shortcuts
  from shared in-process state that a single-node `submitblock` test might accidentally rely on.
- A resync bug that only manifests when a *second, independent* daemon has to catch up cold (no
  prior familiarity with the winning branch's history) rather than one daemon that already saw
  both branches locally.

## Caveats

- Do not attempt to implement this against the current shared-daemon harness — it would either
  silently pass for the wrong reason (both nodes actually sharing state through the daemon) or
  produce daemon-side concurrency errors that look like test bugs but are actually harness
  limitations.
- Once per-node ports land, reuse `ctam_node_args()`'s pattern from `ctam_mining_flows.py` rather
  than inventing a new node-arg helper.

## Success criteria (once unblocked)

- Two independently-mining nodes with independent CTAM daemons converge to the same tip and the
  same dial values after reconnecting.
- The losing node's CTAM daemon resyncs its `context_size` to match the winning branch, starting
  from cold (no prior exposure to that branch).
- No consensus divergence between the two nodes' final state (`getblockheader` agrees on `bits`,
  `major_work_ctx_size`, `minor_work_rounds` for every shared block).
