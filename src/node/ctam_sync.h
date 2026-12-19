// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_NODE_CTAM_SYNC_H
#define BITCOIN_NODE_CTAM_SYNC_H

#include <crypto/ctam_client.h>

#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>

class CBlockIndex;
class ChainstateManager;

namespace Consensus {
struct Params;
}

namespace node {

/**
 * True iff the CTAM server is configured for **this network**.
 *
 * Compares the server's `network_s0_hash` against S0 derived from chain
 * parameters alone -- domain tag, pinned floor context size, seed blob digest,
 * seeding flag. Nothing in the local derivation is read from the server, which
 * is what makes it an identity rather than an echo: a server configured for
 * another network cannot produce a matching value whatever it reports about
 * itself.
 *
 * Checked once, at startup, before anything else touches the server; a
 * mismatch is fatal and never retried, because the answer will not change
 * until an operator edits a configuration.
 *
 * Returns true when this network pins no CTAM identity
 * (`ctam_resize_seed_blob_sha256` empty) -- there is nothing to compare against.
 */
bool CheckCtamNetworkIdentity(const CtamRestClient::InfoResult& info, const Consensus::Params& params);

//! Human-readable diagnosis of a CheckCtamNetworkIdentity() failure: both hex
//! values plus the inputs this node derives S0 from, since the operator's next
//! step is to fix a configuration and one hash comparison cannot say which
//! input differs.
std::string CtamNetworkIdentityMismatchMessage(const CtamRestClient::InfoResult& info, const Consensus::Params& params);

//! True iff the server's genesis, the digest of the genesis header against the
//! state before it, is this network's hashGenesisBlock.
bool CheckCtamGenesis(const CtamRestClient::InfoResult& info, const Consensus::Params& params);

//! True iff the CTAM server's epoch, `epoch_blocks` of `GET /info`, is this
//! network's retarget interval, DifficultyAdjustmentInterval(). The server
//! accepts a width change only where its own epoch closes, so a server on
//! another epoch refuses this chain's first memory step.
bool CheckCtamEpoch(const CtamRestClient::InfoResult& info, const Consensus::Params& params);

//! Diagnosis of a CheckCtamEpoch() failure, naming both epoch lengths.
std::string CtamEpochMismatchMessage(const CtamRestClient::InfoResult& info, const Consensus::Params& params);

//! Connect `blocks` on the CTAM server, oldest first, each one's parent
//! connected before it. A block the server already has is skipped. Throws if
//! the server hashes a header to anything but its index entry's id, or refuses
//! one.
void ConnectCtamBlocks(CtamRestClient& client, const std::vector<const CBlockIndex*>& blocks);

//! The blocks from the highest ancestor of `target` the server has connected,
//! exclusive, up to `target`, inclusive, oldest first. Walks back one
//! GET /blocks/{hash}/context at a time; genesis is always connected.
std::vector<const CBlockIndex*> CtamMissingLineage(CtamRestClient& client, const CBlockIndex* target);

//! How many epochs of lineage a running node connects on the CTAM server by
//! itself. A server that lacks more is connected at node start, which has no
//! limit.
inline constexpr int CTAM_REPAIR_MAX_EPOCHS{2};

//! The CTAM server lacks more lineage than a running node connects.
class CtamRepairLimitError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

//! Connect the lineage of `target` the CTAM server lacks, counting blocks on
//! the walk back from `target`. Once the count passes CTAM_REPAIR_MAX_EPOCHS
//! epochs, logs an error and throws CtamRepairLimitError with nothing
//! connected. Returns the number of blocks connected.
std::size_t RepairCtamLineage(CtamRestClient& client, const CBlockIndex* target, const Consensus::Params& params);

//! Startup reconciliation: from the highest tip the server reports that is on
//! the active chain, connect every block after it up to the active tip. Tips
//! off the active chain are left alone. Nothing is rewound and nothing reset.
//! Returns the number of blocks connected.
std::size_t ConnectCtamToActiveTip(ChainstateManager& chainman, CtamRestClient& client);

} // namespace node

#endif // BITCOIN_NODE_CTAM_SYNC_H
