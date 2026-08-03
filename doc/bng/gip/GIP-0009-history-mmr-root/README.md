# BNG-0009: History MMR Root Commitment

**Status**: drafted
**Created**: 2026-07-15

## Abstract

This GIP completes support for the `hashHistoryMMRRoot` field introduced by GIP-0004. Each non-genesis block commits to a Merkle Mountain Range (MMR) containing the block hashes of every ancestor, ordered from genesis through the candidate's parent. Block-template construction computes the branch-specific root, and contextual header validation rejects a block whose commitment does not match its parent history.

## Motivation

GIP-0004 added `hashHistoryMMRRoot` to the BNG header (115 bytes then; 119 since GIP-0003 added `nHeight`), block-index serialization, RPC output, and the Python test framework. It intentionally left the value as a placeholder. The current implementation still:

- calls `pblock->hashHistoryMMRRoot.SetNull()` in `BlockAssembler::CreateNewBlock()`;
- performs no consensus check of the field in `CheckBlockHeader()` or `ContextualCheckBlockHeader()`;
- stores and reports whatever value a peer supplied; and
- tests only that changing the field changes the block hash.

Consequently, the field consumes consensus-critical header space without committing to history. A defined accumulator makes that commitment useful for later compact history proofs while detecting an incorrect history root as soon as a header is processed.

## Goals

- Define one deterministic, independently implementable history MMR.
- Commit each block to its complete ancestor sequence without a circular dependency on its own hash.
- Support efficient append, competing branches, reorgs, restart, and reindex.
- Validate the commitment during header processing, before block data is required.
- Allow peers to request and independently verify inclusion and append-only consistency proofs.
- Preserve the header format (119 bytes since GIP-0003's `nHeight`) and existing RPC field names.

## Non-goals

- Committing transactions, UTXO state, or block payloads separately from their existing block-hash commitments.
- Pruning or replacing the normal block index.
- Changing proof of work, chainwork, or chain selection.

## Specification

### 1. Committed history

Let `B_i` be the consensus block hash at height `i`, computed from the complete serialized BNG header. For a candidate block at height `h > 0`, `hashHistoryMMRRoot` MUST be the MMR root of:

```text
B_0, B_1, ... B_(h-1)
```

The candidate block is not a leaf in its own commitment. Its hash becomes the final leaf used to construct the commitment in each child. This avoids a circular hash definition.

The genesis block has no ancestors and MUST use the all-zero `uint256` as its history MMR root.

### 2. Hash and byte conventions

`H(x)` is SHA256d: SHA-256 applied twice to the exact byte string `x`.

A block hash or intermediate `uint256` is encoded as the 32 bytes produced by normal Bitcoin/BNG consensus serialization of `uint256`. Display hex and RPC byte order MUST NOT be used as hash input.

The following one-byte domain tags are consensus constants:

```text
LEAF_TAG = 0x00
NODE_TAG = 0x01
BAG_TAG  = 0x02
```

Hashes are constructed as follows:

```text
leaf(block_hash) = H(LEAF_TAG || serialize_uint256(block_hash))
node(left, right) = H(NODE_TAG || serialize_uint256(left) || serialize_uint256(right))
bag(left, right)  = H(BAG_TAG  || serialize_uint256(left) || serialize_uint256(right))
```

The tags prevent a leaf, an internal MMR node, and the peak-bagging tree from sharing a hash domain.

### 3. MMR append and peaks

Accumulator state consists of a leaf count and zero or more perfect-tree peaks. Peaks are ordered from largest/oldest to smallest/newest. There is one peak for every set bit in the binary representation of the leaf count.

To append a block hash:

1. Set `carry = leaf(block_hash)` and `level = 0`.
2. While a peak already exists at `level`, set `carry = node(existing_peak, carry)`, remove that peak, and increment `level`.
3. Store `carry` as the peak at `level`.

The existing peak is always the left child and the new carry is always the right child. Implementations MAY store peaks indexed by level; when producing a root they MUST order them from highest level to lowest level.

### 4. Bagged root

For an empty accumulator, the root is the all-zero `uint256`.

For a non-empty accumulator, list the peaks from largest/oldest to smallest/newest as `P_0 ... P_(k-1)` and fold from left to right:

```text
root = P_0
for i = 1 .. k-1:
    root = bag(root, P_i)
```

No additional hash is applied when the MMR has exactly one peak.

### 5. Contextual consensus rule

History-root validation is contextual because it depends on the selected parent.

For a block whose parent is `pindexPrev`, validation MUST:

1. load or reconstruct the MMR state representing all blocks through `pindexPrev->pprev`;
2. append `pindexPrev->GetBlockHash()`; and
3. require the resulting root to equal the candidate's `hashHistoryMMRRoot`.

A mismatch MUST invalidate the header with reject reason `bad-history-mmr-root`.

The check belongs in `ContextualCheckBlockHeader()`, so it applies consistently to `headers`, `submitheader`, compact-block/header-first processing, and full block acceptance. It MUST NOT depend on whether the parent is on the active chain. Side branches use the state of their own parent and therefore reorg without rewriting any accumulator commitment.

Genesis validation MUST separately require a null history root.

### 6. Activation

Each network MUST define a consensus parameter `nHistoryMMRActivationHeight`.

- Below the activation height, `hashHistoryMMRRoot` MUST be null. This preserves the deterministic behavior of the existing stub.
- At and above the activation height, the contextual rule in section 5 applies.
- The first activated block commits to the complete history from genesis through its parent, including pre-activation block hashes. Activation does not reset the accumulator.

For a new network, the recommended activation height is `1`. An existing network MUST choose and publish a future activation height before deployment. Changing this parameter or enforcing the rule retroactively is a consensus change.

### 7. Mining and block templates

`BlockAssembler::CreateNewBlock()` MUST derive the next root from the selected tip's MMR state and assign it before proof-of-work input is created or `TestBlockValidity()` runs.

`getblocktemplate` continues to expose the value as `historymmrroot`. Template consumers MUST treat it as immutable unless they also change `previousblockhash` and recompute the commitment for that branch. Because the field is part of the header, changing it invalidates existing CTAM or SHA256d work.

### 8. Accumulator state and storage

The peak representation is implementation state, not a new consensus serialization format. The reference implementation SHOULD provide a small `HistoryMMRState` abstraction containing a leaf count and peaks, with pure append and root operations.

The node MUST be able to obtain the state for any accepted parent, including a parent on a side branch. An implementation MAY use a memory cache plus block-tree database records keyed by block hash. Cached or persisted state MUST be treated as reconstructible: it can be rebuilt deterministically from the ancestor block hashes during reindex or after a database-version upgrade.

Persisted MMR metadata MUST NOT be added to `CBlockHeader` or hashed into `CBlockIndex`. Database writes should be batched with the corresponding block-index updates so a crash cannot leave trusted partial state. On load, missing state is reconstructed; inconsistent state is an initialization error or is discarded and rebuilt, never accepted as consensus truth.

The append operation is `O(log h)`. Root calculation is `O(log h)`. Validation MUST NOT rescan the chain from genesis for every header.

### 9. RPC and diagnostics

The existing `historymmrroot` fields in `getblockheader`, block JSON, and `getblocktemplate` remain unchanged.

Implementations SHOULD add `getblockheader` fields that aid diagnostics without changing consensus:

- `historymmrleafcount`: the number of ancestor leaves committed by this block;
- `historymmractive`: whether enforcement is active at this height.

Debug logging for a mismatch SHOULD include the block hash, height, supplied root, and expected root.

### 10. P2P proof capability

Nodes that retain or can reconstruct MMR nodes SHOULD be able to serve history proofs. Proof serving is not part of block validity: a full node validates an incoming header by calculating the expected root from its locally accepted parent state, never by trusting a proof supplied alongside that header.

Proof messages provide two additional capabilities:

- an **inclusion proof** shows that a block hash at a particular height is a leaf in the history committed by a later anchor header; and
- a **consistency proof** shows that the history committed by an older anchor is an exact prefix of the history committed by a newer anchor.

Peers MUST explicitly advertise MMR-proof support before these messages are requested. The service-bit assignment is to be frozen before this GIP is accepted; this draft names the capability `NODE_HISTORY_MMR` without assigning a numeric bit that might collide with another in-tree service.

An implementation MUST rate-limit proof requests, bound all vectors before allocation, and permit proof serving to be disabled independently of consensus validation. A node MAY decline a request when the requested data has been pruned or is outside its configured serving policy.

### 11. Inclusion-proof messages

The request command is `getmmrproof` and contains:

```text
anchor_block_hash  uint256
leaf_height        uint32
```

The anchor identifies the block header whose `hashHistoryMMRRoot` is to be proven. Because an anchor at height `h` commits exactly `h` leaves, a request is valid only when `leaf_height < h`.

The response command is `mmrproof` and contains:

```text
anchor_block_hash  uint256
leaf_height        uint32
leaf_block_hash    uint256
mountain_level     uint8
path_count         CompactSize
path               path_count * (direction:uint8, sibling:uint256)
peak_count         CompactSize
other_peaks        peak_count * (level:uint8, hash:uint256)
```

`direction` is `0` when the sibling is the left input and `1` when it is the right input. Any other value is invalid. `path_count` MUST equal `mountain_level`. `other_peaks` MUST contain every peak except the peak reconstructed by `path`, with unique levels in descending order. The complete peak-level set MUST equal the set bits of the anchor leaf count.

The verifier:

1. obtains the anchor height and committed root from a locally accepted or otherwise trusted anchor header;
2. requires the response anchor and leaf height to match its request;
3. derives the unique mountain and the left/right path directions for `leaf_height` from the anchor leaf count, and requires them to match `mountain_level` and every supplied direction;
4. hashes `leaf_block_hash` with `leaf()` and applies each sibling in bottom-up order using `node()` and its direction;
5. inserts the result at `mountain_level`, rejects duplicate, missing, or impossible peak levels; and
6. bags all peaks from highest level to lowest level and compares the result with the anchor's `hashHistoryMMRRoot`.

The proof establishes membership of the returned block hash. If the requester asked about a block hash it already knows, it MUST additionally compare that expected hash with `leaf_block_hash`.

An unsuccessful request receives the existing `notfound` message with an MMR-proof inventory type assigned before acceptance, or disconnect-free silence where local anti-fingerprinting policy requires it. Proof failure MUST NOT mark the anchor header invalid.

### 12. Consistency-proof messages

The request command is `getmmrstate` and contains:

```text
old_anchor_hash  uint256
new_anchor_hash  uint256
```

The response command is `mmrstate` and contains:

```text
old_anchor_hash  uint256
new_anchor_hash  uint256
old_peak_count   CompactSize
old_peaks        old_peak_count * (level:uint8, hash:uint256)
suffix_count     CompactSize
suffix_subtrees  suffix_count * (start_height:uint32, level:uint8, hash:uint256)
```

Let `m` and `n` be the old and new anchor heights. These are also their committed leaf counts. A request requires `m <= n`, and both anchors MUST lie on the same branch with the old anchor an ancestor of the new anchor.

`old_peaks` MUST contain exactly the peak levels implied by `m`, in descending order, and MUST bag to the old anchor's committed root. `suffix_subtrees` is the unique canonical decomposition of the half-open leaf range `[m, n)` into the largest aligned perfect subtrees, ordered by increasing `start_height`. For each entry:

```text
size = 2^level
start_height % size == 0
```

The first subtree starts at `m`, every subsequent subtree starts immediately after the preceding one, and the final subtree ends at `n`. At each position the level MUST be the largest level satisfying alignment without extending beyond `n`; non-canonical decompositions are invalid.

To verify consistency, the requester:

1. obtains both heights and roots from locally accepted or otherwise trusted headers;
2. verifies and bags `old_peaks` against the old root;
3. appends each suffix subtree to the peak state using the same left-to-right carry rule as ordinary append, starting at the subtree's declared level; and
4. bags the resulting peaks and compares them with the new root.

Appending a subtree at level `k` is valid only when the current leaf count is aligned to `2^k`. While a peak exists at that level, it is the left child, the appended subtree is the right child, and the result carries to the next level. The leaf count increases by `2^k`.

For `m == n`, the suffix is empty and the two committed roots MUST be equal. A valid consistency proof demonstrates an append-only prefix relationship under the collision and second-preimage resistance of SHA256d; it does not demonstrate that either anchor is on the best-work chain.

### 13. Proof storage and privacy

Consensus validation needs only branch peak state, but serving arbitrary inclusion proofs efficiently also requires retained internal MMR nodes. Implementations SHOULD store those nodes content-addressed or indexed by branch and MMR position, and MUST regard them as reconstructible cache data.

Pruned nodes MAY advertise restricted proof service and return proofs only for retained ranges. Nodes MUST NOT claim an unqualified proof-service capability if normal operation causes most advertised requests to fail.

Proof requests reveal which historical heights and branches interest a requester. Wallet and light-client implementations SHOULD use peer rotation, request batching, or an anonymity network when this metadata is sensitive.

## Backwards Compatibility

The header layout does not change: nodes and tools that already parse the current 119-byte header continue to parse it.

Consensus behavior does change at activation. Nodes that do not implement GIP-0009 will mine null roots and follow invalid blocks after activation. Existing block-index databases need an MMR-state cache rebuild or a versioned lazy migration, but block files and header serialization do not need conversion.

## Security Considerations

- The commitment is only as collision-resistant as SHA256d and the underlying block hash.
- Domain separation and fixed-width inputs remove structural ambiguity between leaves, MMR nodes, and peak bagging.
- Validation must use the candidate's actual parent rather than the active tip, or valid side branches could be rejected and invalid branch roots accepted.
- Untrusted peers can create many valid-PoW side-branch headers. MMR state must follow existing header admission and pruning/resource limits; it must not create an unbounded cache independent of the block index.
- Proof messages are a CPU, disk-I/O, and bandwidth amplification surface. Serving requires per-peer limits, strict maximum proof sizes, canonical encodings, and no allocation from an unchecked `CompactSize` count.
- A valid proof authenticates data only relative to a root. The verifier must obtain the anchor header and decide whether to trust its chain independently.
- Persisted peaks are an optimization, not trusted consensus data. Recomputing them from accepted ancestor hashes must always produce the authoritative result.
- The commitment proves membership in a particular header history; it does not by itself prove that the history has the most work or is the active chain.

## Deployment / Activation

1. Freeze the hash vectors and activation heights for each network.
2. Implement and test the accumulator with enforcement disabled or set beyond the current tip.
3. Rebuild/populate accumulator state and verify roots independently on at least two implementations or test-vector generators.
4. Activate at height `1` on fresh development networks and at a published future height on any persistent network.
5. Require miners and header-validating nodes to upgrade before activation.

## Reference Implementation

- Add `HistoryMMRState` and domain-separated hashing in a consensus-oriented module such as `src/consensus/history_mmr.{h,cpp}`.
- Add network activation parameters to `Consensus::Params` and chain parameters.
- Replace the null assignment in `src/node/miner.cpp` with branch-specific root calculation.
- Enforce the expected root in `ContextualCheckBlockHeader()` in `src/validation.cpp`, plus the genesis/null pre-activation rules.
- Add reconstructible branch state and database batching in `src/node/blockstorage.*` and the block-tree database layer.
- Add `getmmrproof`/`mmrproof` and `getmmrstate`/`mmrstate` serializers, capability negotiation, request limits, and serving logic in the P2P layer.
- Retain or reconstruct internal MMR nodes needed to serve proofs; do not make this cache consensus-authoritative.
- Keep `src/primitives/block.*`, `src/chain.*`, RPC serialization, and the Python header format unchanged except for optional diagnostic fields.
- Update mining helpers in `test/functional/test_framework/blocktools.py` to calculate the required root when constructing blocks without a template.

## Test Plan

Unit tests MUST include:

- empty, one-leaf, and deterministic multi-leaf vectors across peak merge boundaries;
- fixed roots for leaf counts `1, 2, 3, 4, 7, 8, 9`, including exact serialized byte order;
- append equivalence between incremental construction and reconstruction;
- mutation tests for leaf order, domain tags, left/right order, and peak-bag order;
- genesis, pre-activation null, first-activated-block, and post-activation validation;
- rejection of null, stale, arbitrary, and active-tip-derived roots on a side branch.

Functional tests MUST include:

- `getblocktemplate` returning the expected root and a mined block preserving it;
- `submitheader` and `submitblock` rejecting `bad-history-mmr-root`;
- a fork and reorg where both branches have independently correct roots;
- restart, `-reindex`, and `-reindex-chainstate` producing identical roots;
- invalidation/reconsideration and pruning modes; and
- CTAM mining work changing when the history root changes.
- valid and invalid inclusion proofs for every peak shape around the selected leaf;
- consistency proofs across equal, adjacent, power-of-two, and multi-peak leaf counts;
- rejection of non-canonical subtree decomposition, invalid directions, duplicate peak levels, oversized vectors, unknown anchors, and cross-branch consistency requests; and
- proof serving behavior for pruned data, disabled serving, capability negotiation, and per-peer rate limits.

Use the shared build and test workflow in `doc/bng/development/README.md`.

## Open Questions

- What activation height should each persistent BNG network use?
- Should proof-generation and proof-verification RPCs be standardized in a later GIP?
- Which unused service bit and `notfound` inventory type should be assigned to `NODE_HISTORY_MMR` and MMR proofs?
- What exact per-message proof-size and request-rate limits should be frozen before acceptance?
- Should reconstructed MMR state be eagerly persisted during reindex or populated lazily per branch?

## Changelog

- 2026-07-15: drafted
