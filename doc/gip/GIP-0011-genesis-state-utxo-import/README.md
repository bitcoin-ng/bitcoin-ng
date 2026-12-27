# GIP-0011: Genesis State from Bitcoin's UTXO Set, and the Foundation Fund

**Status**: drafted
**Created**: 2026-12-27
**Source**: design discussion of 2026-12-27; issues [0024](../../issues/0024-utxo-state-from-bitcoin.md) and [0025](../../issues/0025-foundation-premine.md)

## Abstract
BNG mainnet starts with a copy of Bitcoin's unspent transaction outputs, taken at one Bitcoin block, the snapshot block, and written into the first blocks of BNG's own chain as transactions. An imported output can be claimed on BNG, and only on BNG, with the Bitcoin private keys that control it on Bitcoin, until BNG's first halving at block 210,000. Outputs created before Bitcoin block 840,000 are dormant. Dormant outputs, and outputs that are dust, provably unspendable or visibly time-locked, are not imported. Their value goes to a fund for a future BNG foundation, together with the part of Bitcoin's 21 million coins not yet mined at the snapshot, so the import creates exactly 21 million coins. BNG mines 21 million coins of its own beside the 21 million of Bitcoin's schedule, so the supply limit is 42 million.

## Motivation
BNG has to decide what its chain holds at block 0, and that decision is part of the genesis and cannot be changed after launch.

- **Holders.** Starting from Bitcoin's coins gives every Bitcoin holder the same holding on BNG, and no one's share is diluted by the import itself.
- **A foundation.** BNG needs a funded foundation. Funding it from coins that are abandoned, unspendable or too small to spend takes nothing from an active holder.
- **Miners.** BNG's proof of work is new, so its miners need a full reward schedule of their own.

Nothing moves on Bitcoin. The import is a copy, and Bitcoin's chain is not changed or consulted after the snapshot.

## Goals

- every imported output is spendable with the keys and scripts that spend it on Bitcoin
- a transaction valid on one chain is invalid on the other
- the imported coins are part of the chain, so a node gets them by validating blocks like any others
- the supply never exceeds 42 million coins

## Non-goals

- a bridge, a peg or any later transfer between Bitcoin and BNG
- the foundation's governance; this GIP defines how its fund is filled and who holds it until the foundation exists
- the mainnet genesis time and the DNS seeds, which are [GIP-0006](../GIP-0006-pre-genesis-checks/README.md)'s

## Specification

### 1. The snapshot
The import is derived from Bitcoin's UTXO set as it stands after one Bitcoin block.

- The snapshot block MUST be a block of Bitcoin's most-work chain, named by height and hash. It MUST be at or after block 840,000.
- The snapshot block MUST be buried deeply enough before launch that Bitcoin will not reorganise past it.
- The snapshot block is not chosen yet; see [Open Questions](#open-questions).

### 2. Two classes of output
Every output in the snapshot is either excluded or live. An output is excluded when any of the four tests below holds.

```text
excluded   dormant: created in a Bitcoin block below height 840,000
           dust
           provably unspendable
           visibly time-locked
live       every other output
```

- **Excluded** outputs MUST NOT be imported. Their value is part of the foundation fund ([the foundation fund](#4-the-foundation-fund)).
  - *Dormant* is an output whose creating block is below height 840,000, the halving of April 2024. The test reads only the output's age: it applies to every such output, whoever holds it, the earliest coinbase outputs included.
  - *Dust* is an output whose value is below a fixed threshold. The threshold is an [open question](#open-questions).
  - *Provably unspendable* is an output whose script can never be satisfied, decided from the script alone.
  - *Visibly time-locked* is an output whose lock is readable in its `scriptPubKey`. A lock inside a script that the output commits to only by hash cannot be seen in the snapshot, and such an output is live unless another test excludes it.
- **Live** outputs MUST be imported unchanged.

The tests apply to outputs, not to addresses or wallets. An address that received coins on both sides of the cutoff holds a dormant output and a live one.

### 3. Claiming an imported output
An imported output is claimed on BNG with the keys that spend it on Bitcoin, under BNG's signature rules.

- An imported output MUST keep its value and `scriptPubKey`. Its outpoint is new: the import transaction that creates it on BNG, and its position there. A wallet finds its coins by scanning the import blocks for its scripts.
- A spend MUST satisfy the output's script under BNG's script rules, with signatures made under [GIP-0002](../GIP-0002-prevent-replay-attacks/README.md). A signature made for Bitcoin MUST NOT verify on BNG.
- A claim MUST pay only to the post-quantum outputs of [GIP-0012](../GIP-0012-post-quantum-signatures/README.md). It is the one place BNG accepts an elliptic-curve signature.

### The claim window
A live output can be claimed for a limited time.

- A claim MUST be included in a BNG block below height 210,000, BNG's first halving. At the 10-minute target spacing that is about four years.
- From block 210,000 on, a claim is invalid, and BNG accepts no elliptic-curve signature.
- An imported output not claimed by then is frozen: it stays in the chain and can never be spent. Its value does not go to the foundation fund.
- How a height-based lock inside an imported script is evaluated is an [open question](#open-questions).

### 4. The foundation fund
The fund is everything of Bitcoin's 21 million coins that is not a live output, credited once, in the import blocks.

```text
fund = 21000000 * COIN - sum of the values of all live outputs
```

- The fund MUST be credited with exactly this value, so the import totals `21000000 * COIN`.
- The formula covers every excluded output, the coins Bitcoin has not mined at the snapshot block, and coins Bitcoin's schedule allowed but no miner ever claimed. None of them needs to be counted on its own.
- The fund is controlled by the project owner, through a key the owner holds, until a foundation exists to take it over.
- The fund has no lock-up: its coins are spendable once the import blocks are connected, subject only to the rules every output is under.
- The fund's script is an [open question](#open-questions). An accepted version of this GIP MUST pin it.

### 5. Supply
BNG's supply is Bitcoin's schedule plus one schedule of its own.

- BNG's block reward keeps the inherited schedule: 50 coins, halved every 210,000 blocks, which pays just under 21 million coins.
- `MAX_MONEY` (`src/consensus/amount.h`) MUST be `42000000 * COIN`.
- The import creates `21000000 * COIN`: the live outputs and the fund. Bitcoin's later mining is not followed, and BNG starts its own 21 million from block 1.

### 6. The import blocks
The imported coins enter the chain as transactions in its first blocks, the import blocks, and not as a state file beside the node.

- The import blocks are blocks 1 to N, directly above the genesis block. They are ordinary blocks of the chain: mined with CTA-SHA256, stored, served to peers and validated by every node.
- Each import block carries import transactions. An import transaction has no inputs and creates live outputs; the fund's output is created the same way.
- An import transaction MUST NOT appear above block N, and the import transactions of blocks 1 to N MUST create exactly `21000000 * COIN`.
- An imported output and the fund's output are spendable at once: no maturity period applies to an import transaction's outputs.
- The import blocks are mined by the project before the public launch and published with it.
- An import block is under every size and weight limit of an ordinary block. No limit is raised for the import, in consensus, in the network protocol or in block storage.
- The import blocks' timestamps are spaced at the 10-minute target, and the genesis time is set that far before the launch, so the difficulty rules see an ordinary rate of blocks. No block is exempt from retargeting.
- The content of the import blocks is fixed before launch. A node MUST refuse an import block that differs from it.
- The number of import blocks follows from the number of live outputs: about 26,000 outputs fit in a block, so about 385 blocks for every 10 million outputs.
- How their content is pinned, the order of the outputs, and whether they pay a block reward are [open questions](#open-questions).

## Backwards Compatibility
BNG has no deployed network, so nothing running breaks. Mainnet's genesis block changes, and with it every mainnet block id and everything derived from the genesis.

`MAX_MONEY` doubles. Every range check in the node follows the constant, and tests that pin the 21 million limit change with it.

Regtest and the test networks have no import blocks unless a later GIP says otherwise.

## Security Considerations

- **Key exposure.** To spend an imported output a holder uses Bitcoin private keys in BNG software. A holder SHOULD move the Bitcoin coins to fresh keys first; BNG's documentation MUST say so.
- **Replay.** Safety against replay rests on GIP-0002 in both directions, and its tests are a precondition of this GIP.
- **Dormant holders.** A holder who has not moved coins since April 2024 gets nothing for them on BNG, and has no later claim. Moving the coins on Bitcoin before the snapshot block makes them live. Whether the cutoff and the snapshot block are announced before the snapshot is taken is an [open question](#open-questions), since it decides who can do that.
- **The fund's size.** Coins unmoved since April 2024 are a large part of Bitcoin's supply, so the fund is the largest holding on BNG from genesis, held by one key and spendable at once. The safety of that key, and the market's trust in how it is used, carry that risk.
- **Hidden time locks.** A lock on a Bitcoin height inside a hashed script would stay closed for years on a chain that starts at height 0, unless a rule translates the height.
- **The import blocks' number.** The live outputs take hundreds to thousands of ordinary blocks, which every new node downloads and validates once.
- **The backdated genesis.** The genesis time lies before the launch by the import blocks' span, about a week for every 1,008 blocks. [GIP-0006](../GIP-0006-pre-genesis-checks/README.md) fixes the genesis time, and it MUST account for that span.
- **The import blocks' content.** Whoever mines the import blocks chooses nothing: their content is pinned, and a block that differs is invalid.

## Deployment / Activation

1. measure, on a Bitcoin node, the value and the number of outputs in each class for the cutoff of block 840,000
2. settle the open questions and accept this GIP
3. build the snapshot tool and the import blocks behind a regtest option, with a small synthetic snapshot
4. run the import on BNG's public test network ([GIP-0008](../GIP-0008-bng-public-test-network/README.md))
5. choose the snapshot block
6. take the snapshot, mine the mainnet genesis and the import blocks, and launch under [GIP-0006](../GIP-0006-pre-genesis-checks/README.md)

## Reference Implementation
Nothing is built. The places it will touch:

- `src/consensus/amount.h` for `MAX_MONEY`
- `src/kernel/chainparams.cpp` for the pinned content of the import blocks
- `src/validation.cpp` for the import transaction and the rules of blocks 1 to N
- a tool that classes a Bitcoin UTXO dump and writes the import transactions

## Test Plan
Unit tests MUST include:

- the classification of each output class, including an address with outputs on both sides of the cutoff
- the supply limit at `42000000 * COIN`
- the fund's value: `21000000 * COIN` less the live outputs, and an import that totals `21000000 * COIN`

Functional tests MUST include:

- a live output claimed with a BNG signature, the same claim refused with a Bitcoin signature, and a claim refused at block 210,000
- a dormant output absent from the import blocks
- a node refusing an import block whose content is not the pinned one, and an import transaction above block N
- the fund's balance after the import blocks

## Open Questions

- **The snapshot block.** Its height and hash.
- **The dust threshold.** In satoshis.
- **Hidden height locks.** Whether a lock on a block height is evaluated against BNG's height plus the snapshot height, so that it opens after about as many blocks as on Bitcoin, and whether visibly locked outputs are then imported under the same rule.
- **The fund's script.** The key or keys behind it, and whether it is a single key or a multisignature.
- **The import blocks.** How their content is pinned (in the genesis block or in the chain parameters), the order of the outputs, and whether they pay a block reward.
- **Announcing the cutoff.** Whether the cutoff and the snapshot block are published before the snapshot is taken.
- **The class sizes.** The value in each class, measured for block 840,000.

## Changelog
- 2026-12-27: drafted; dormant outputs are excluded at genesis, with no claim window; the fund is 21 million coins less the live outputs; the import is carried by the chain's first blocks; live outputs are claimable until block 210,000, and unclaimed ones are frozen; the import blocks are of ordinary size, mined before launch, under a backdated genesis
