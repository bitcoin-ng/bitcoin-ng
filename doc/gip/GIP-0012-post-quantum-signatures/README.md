# GIP-0012: Post-Quantum Signatures with ML-DSA

**Status**: drafted
**Created**: 2026-12-27
**Source**: design discussion of 2026-12-27

## Abstract
BNG signs transactions with ML-DSA, the module-lattice signature scheme of FIPS 204, and with nothing else. Every output created on BNG is locked to an ML-DSA key. The one exception is the claim of an output imported from Bitcoin under [GIP-0011](../GIP-0011-genesis-state-utxo-import/README.md): inside that GIP's claim window it is authorised by the elliptic-curve signature its Bitcoin script asks for, and it may pay only to ML-DSA outputs. When the window closes BNG accepts no elliptic-curve signature at all.

## Motivation
ECDSA and Schnorr signatures over secp256k1 can be forged by a large enough quantum computer, from the public key alone. A chain that launches now can start without that exposure, where an existing chain has to migrate.

- **New coins.** Every coin mined or received on BNG is under a post-quantum key from the start.
- **Imported coins.** They arrive under Bitcoin's keys, so claiming one takes one last elliptic-curve signature. That signature can only pay to ML-DSA, and only for a limited time, so the exposure ends for every coin at a known block.
- **Cost.** ML-DSA keys and signatures are far larger than elliptic-curve ones, and the chain grows with them. BNG accepts that cost.

## Goals

- no output created on BNG can be spent with an elliptic-curve signature
- inside the claim window, every imported output can be claimed into an ML-DSA output by its Bitcoin key holder
- after the claim window, the node verifies no elliptic-curve signature

## Non-goals

- a post-quantum key exchange for the peer-to-peer transport
- proof of work, which does not rest on signatures
- hybrid signatures that combine an elliptic-curve and a post-quantum scheme

## Specification

### 1. The signature scheme
BNG's signature scheme is ML-DSA as FIPS 204 defines it.

- The parameter set MUST be ML-DSA-65, for the whole chain. It is the middle of the three, at NIST security category 3, and trades a larger chain for more margin than ML-DSA-44.

```text
parameter set   public key   signature
ML-DSA-44       1312 bytes   2420 bytes
ML-DSA-65       1952 bytes   3309 bytes   (BNG)
ML-DSA-87       2592 bytes   4627 bytes
secp256k1       33 bytes     64 to 72 bytes   (for comparison)
```

- A signature MUST commit to the transaction as [GIP-0002](../GIP-0002-prevent-replay-attacks/README.md) requires, so it is valid on BNG alone.

### 2. Native outputs
Every output created on BNG is a native output, locked to ML-DSA keys.

- A transaction output created in a block above the import blocks MUST be a native output. A block that creates any other spendable output type is invalid.
- A native output SHOULD commit to its public key by hash, so the key takes chain space only when the output is spent.
- The output format, the address format and the script rules for more than one key are [open questions](#open-questions).

### 3. Claiming an imported output
An imported output keeps its Bitcoin script and is claimed once, into native outputs, inside the claim window of [GIP-0011](../GIP-0011-genesis-state-utxo-import/README.md#the-claim-window).

- A claim is an input that spends an imported output. It MUST satisfy that output's script with the elliptic-curve signatures the script asks for.
- Every output of a transaction that contains a claim MUST be a native output.
- Elliptic-curve signature checks MUST succeed only in a claim, and only in a block inside the claim window. Everywhere else they fail.
- There is no other path from an elliptic-curve key to a coin on BNG: native outputs are never spent with one, and no later migration exists.

### 4. The foundation fund and block rewards
Coins that BNG itself creates never pass through an elliptic-curve key.

- The fund's output in the import blocks MUST be a native output.
- A block reward MUST be paid to native outputs.

## Backwards Compatibility
BNG has no deployed network, so nothing running breaks.

Bitcoin wallets and address formats do not work on BNG beyond the one spend of an imported output. Hierarchical key derivation as Bitcoin wallets use it rests on elliptic-curve arithmetic and does not carry over; BNG's wallet needs its own derivation.

The test suite signs with elliptic-curve keys throughout. Every test that creates an output or signs a transaction changes.

## Security Considerations

- **Exposure of imported coins.** An imported output stays forgeable by a quantum attacker until it is claimed or the window closes. An output whose public key is already known, as with a reused address, is exposed from the first block.
- **The scheme's age.** ML-DSA is a standard, but younger than elliptic-curve signatures. A break of it would affect every native output, and BNG has no second scheme to fall back on.
- **Size and validation cost.** A spend grows from about a hundred bytes to several kilobytes. Block size limits, relay limits, fees, disk use and initial sync time all follow. The cost MUST be measured before the limits are set.
- **The implementation.** The ML-DSA code is new to the node and consensus-critical: two implementations that disagree on one signature split the chain. It MUST be checked against the FIPS 204 test vectors.

## Deployment / Activation

1. choose the implementation
2. define the native output, its address format and its script rules
3. build it on regtest, with the wallet and the test framework signing in ML-DSA
4. measure block sizes and validation times, and set the limits
5. run it on BNG's public test network ([GIP-0008](../GIP-0008-bng-public-test-network/README.md)) with imported outputs
6. launch mainnet with it; there is no activation height

## Reference Implementation
Nothing is built. The places it will touch:

- a vendored ML-DSA implementation, and its build
- `src/script/interpreter.cpp` and `src/pubkey.*` for signature checks and key types
- `src/policy/` and `src/consensus/consensus.h` for size and weight limits
- `src/wallet/` and `src/key.*` for keys, derivation, addresses and signing
- the functional test framework's key and signing code

## Test Plan
Unit tests MUST include:

- the FIPS 204 known-answer vectors for ML-DSA-65
- a native output spent with a valid signature, and refused with a signature that is altered, for another message, or elliptic-curve

Functional tests MUST include:

- an imported output claimed into a native output with its Bitcoin key
- a claim refused when one of its transaction's outputs is not native
- a claim refused in the first block after the claim window
- a block refused when it creates an output that is not native
- an elliptic-curve signature refused on a native output

## Open Questions

- **The implementation.** Which library, and how it is vendored.
- **The native output.** Its format, its address encoding, and whether the public key is committed by hash.
- **Scripts.** Multisignature, time locks and the other script features on native outputs.
- **Limits.** Block size and weight, standardness and fee rules for transactions several kilobytes large.
- **Wallet keys.** Deterministic derivation of ML-DSA keys from a seed.

## Changelog
- 2026-12-27: drafted; the parameter set is ML-DSA-65; elliptic-curve signatures are accepted only in a claim, inside the claim window
