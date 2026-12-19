// Copyright (c) 2026 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <node/ctam_sync.h>

#include <chain.h>
#include <consensus/params.h>
#include <crypto/ctam_mining.h>
#include <crypto/ctam_trunk_identity.h>
#include <logging.h>
#include <primitives/block.h>
#include <sync.h>
#include <tinyformat.h>
#include <uint256.h>
#include <validation.h>

#include <algorithm>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace node {

bool CheckCtamNetworkIdentity(const CtamRestClient::InfoResult& info, const Consensus::Params& params)
{
    // Networks with no CTAM identity of their own pin nothing, so there is
    // nothing to compare against. Consensus::Params documents the empty digest
    // as exactly that opt-out.
    if (params.ctam_resize_seed_blob_sha256.empty()) return true;

    const auto pinned_blob{CtamTrunkHashFromHex(params.ctam_resize_seed_blob_sha256)};
    if (!pinned_blob) return false; // A malformed pin is a broken build, not a matching server.

    return info.network_s0_hash == ComputeCtamS0(params.ctam_trunk_s0_tag,
                                                 *pinned_blob,
                                                 params.ctam_init_b0_with_random_blob_seed);
}

std::string CtamNetworkIdentityMismatchMessage(const CtamRestClient::InfoResult& info, const Consensus::Params& params)
{
    const auto pinned_blob{CtamTrunkHashFromHex(params.ctam_resize_seed_blob_sha256)};
    const std::string expected{
        pinned_blob ? CtamTrunkHashToHex(ComputeCtamS0(params.ctam_trunk_s0_tag,
                                                       *pinned_blob,
                                                       params.ctam_init_b0_with_random_blob_seed))
                    : std::string{"<this build's pinned seed blob digest is not 64 hex characters>"}};

    return strprintf(
        "This CTAM server is configured for a different network.\n"
        "  network_s0_hash reported by the server:      %s\n"
        "  network_s0_hash from this node's chainparams: %s\n"
        "The inputs to that value, this node's pin versus the server's report:\n"
        "  domain tag:         %s (the server does not report its own)\n"
        "  floor context size: %u\n"
        "  seed blob digest:   %s\n"
        "                  vs. %s\n"
        "  init_b0_with_random_blob_seed: %s\n"
        "Fix the configuration on one side; there is no mode in which these interoperate.",
        CtamTrunkHashToHex(info.network_s0_hash), expected,
        params.ctam_trunk_s0_tag,
        CTAM_S0_FLOOR_CONTEXT_SIZE,
        params.ctam_resize_seed_blob_sha256,
        info.seed_blob_sha256,
        params.ctam_init_b0_with_random_blob_seed ? "true" : "false");
}

bool CheckCtamGenesis(const CtamRestClient::InfoResult& info, const Consensus::Params& params)
{
    return info.genesis == params.hashGenesisBlock.ToString();
}

bool CheckCtamEpoch(const CtamRestClient::InfoResult& info, const Consensus::Params& params)
{
    const int64_t interval{params.DifficultyAdjustmentInterval()};
    return interval > 0 && info.epoch_blocks == static_cast<uint64_t>(interval);
}

std::string CtamEpochMismatchMessage(const CtamRestClient::InfoResult& info, const Consensus::Params& params)
{
    return strprintf(
        "The CTAM server's epoch is %u blocks, and this node's retarget interval is %d blocks.\n"
        "Both sides must use the same epoch: start the CTAM server with --epoch %d "
        "(on regtest, -test=epochblocks=<n> sets the node's).",
        info.epoch_blocks, params.DifficultyAdjustmentInterval(), params.DifficultyAdjustmentInterval());
}

void ConnectCtamBlocks(CtamRestClient& client, const std::vector<const CBlockIndex*>& blocks)
{
    for (const CBlockIndex* index : blocks) {
        const std::string expected{index->GetBlockHash().ToString()};
        std::string hash;
        try {
            hash = client.Connect(SerializeCtamHeader(index->GetBlockHeader())).hash;
        } catch (const CtamRestError& e) {
            if (!e.IsProblem("already-connected") || !e.BlockHash()) throw;
            hash = *e.BlockHash();
        }
        if (hash != expected) {
            throw std::runtime_error(strprintf("CTAM hashed block %s at height %d to %s",
                                               expected, index->nHeight, hash));
        }
    }
}

namespace {
//! The walk back of CtamMissingLineage, given up once more than `max_blocks`
//! blocks are missing.
std::optional<std::vector<const CBlockIndex*>> MissingLineage(CtamRestClient& client, const CBlockIndex* target, std::size_t max_blocks)
{
    std::vector<const CBlockIndex*> missing;
    for (const CBlockIndex* index{target}; index != nullptr && index->pprev != nullptr; index = index->pprev) {
        if (client.Context(index->GetBlockHash().ToString())) break;
        if (missing.size() == max_blocks) return std::nullopt;
        missing.push_back(index);
    }
    std::reverse(missing.begin(), missing.end());
    return missing;
}
} // namespace

std::vector<const CBlockIndex*> CtamMissingLineage(CtamRestClient& client, const CBlockIndex* target)
{
    return *MissingLineage(client, target, std::numeric_limits<std::size_t>::max());
}

std::size_t RepairCtamLineage(CtamRestClient& client, const CBlockIndex* target, const Consensus::Params& params)
{
    const std::size_t limit{static_cast<std::size_t>(CTAM_REPAIR_MAX_EPOCHS * params.DifficultyAdjustmentInterval())};
    const auto missing{MissingLineage(client, target, limit)};
    if (!missing) {
        const std::string message{strprintf(
            "The CTAM server lacks more than %u block(s) (%d epochs) of the lineage of block %s at height %d. "
            "A running node connects no more than that: restart the node, which connects its whole active chain at startup.",
            limit, CTAM_REPAIR_MAX_EPOCHS, target->GetBlockHash().ToString(), target->nHeight)};
        LogError("%s\n", message);
        throw CtamRepairLimitError{message};
    }
    LogDebug(BCLog::CTAM, "CTAM lacks %u block(s) of the lineage of the block at height %d; connecting them\n",
             missing->size(), target->nHeight);
    ConnectCtamBlocks(client, *missing);
    return missing->size();
}

std::size_t ConnectCtamToActiveTip(ChainstateManager& chainman, CtamRestClient& client)
{
    const auto server{client.Blocks()};
    std::vector<const CBlockIndex*> missing;
    {
        LOCK(::cs_main);
        const CChain& active{chainman.ActiveChain()};
        const CBlockIndex* base{active.Genesis()};
        for (const auto& tip : server.tips) {
            const auto hash{uint256::FromHex(tip.hash)};
            if (!hash) continue;
            const CBlockIndex* index{chainman.m_blockman.LookupBlockIndex(*hash)};
            if (index != nullptr && active.Contains(index) && index->nHeight > base->nHeight) base = index;
        }
        for (const CBlockIndex* index{active.Tip()}; index != base; index = index->pprev) {
            missing.push_back(index);
        }
    }
    std::reverse(missing.begin(), missing.end());
    ConnectCtamBlocks(client, missing);
    return missing.size();
}

} // namespace node
