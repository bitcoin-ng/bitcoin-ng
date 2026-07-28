// Copyright (c) 2009-2022 The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bitcoin-build-config.h> // IWYU pragma: keep

#include <chain.h>
#include <chainparams.h>
#include <chainparamsbase.h>
#include <clientversion.h>
#include <common/args.h>
#include <common/system.h>
#include <compat/compat.h>
#include <core_io.h>
#include <crypto/ctam_client.h>
#include <crypto/ctam_mining.h>
#include <streams.h>
#include <util/exception.h>
#include <util/strencodings.h>
#include <util/translation.h>

#include <chrono>
#include <cstdio>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

static const int CONTINUE_EXECUTION=-1;

//! Same endpoint and timeout bitcoind's CTAM-backed miner defaults to, so a
//! grind run and the node it feeds share one daemon without extra arguments.
static const std::string DEFAULT_CTAM_REST_URL{"http://127.0.0.1:8080/"};
static constexpr int DEFAULT_CTAM_TIMEOUT_MS{30000};

const TranslateFn G_TRANSLATION_FUN{nullptr};

static void SetupBitcoinUtilArgs(ArgsManager &argsman)
{
    SetupHelpOptions(argsman);

    argsman.AddArg("-version", "Print version and exit", ArgsManager::ALLOW_ANY, OptionsCategory::OPTIONS);
    argsman.AddArg("-ctamresturl=<url>", strprintf("Base URL of the CTAM REST daemon that computes proof of work for 'grind' (default: %s)", DEFAULT_CTAM_REST_URL), ArgsManager::ALLOW_ANY, OptionsCategory::OPTIONS);

    argsman.AddCommand("grind", "Perform proof of work on hex header string");

    SetupChainParamsBaseOptions(argsman);
}

// This function returns either one of EXIT_ codes when it's expected to stop the process or
// CONTINUE_EXECUTION when it's expected to continue further.
static int AppInitUtil(ArgsManager& args, int argc, char* argv[])
{
    SetupBitcoinUtilArgs(args);
    std::string error;
    if (!args.ParseParameters(argc, argv, error)) {
        tfm::format(std::cerr, "Error parsing command line arguments: %s\n", error);
        return EXIT_FAILURE;
    }

    if (HelpRequested(args) || args.GetBoolArg("-version", false)) {
        // First part of help message is specific to this utility
        std::string strUsage = CLIENT_NAME " bitcoin-util utility version " + FormatFullVersion() + "\n";

        if (args.GetBoolArg("-version", false)) {
            strUsage += FormatParagraph(LicenseInfo());
        } else {
            strUsage += "\n"
                "The bitcoin-util tool provides bitcoin related functionality that does not rely on the ability to access a running node. Available [commands] are listed below.\n"
                "\n"
                "Usage:  bitcoin-util [options] [command]\n"
                "or:     bitcoin-util [options] grind <hex-block-header>\n";
            strUsage += "\n" + args.GetHelpMessage();
        }

        tfm::format(std::cout, "%s", strUsage);

        if (argc < 2) {
            tfm::format(std::cerr, "Error: too few parameters\n");
            return EXIT_FAILURE;
        }
        return EXIT_SUCCESS;
    }

    // Check for chain settings (Params() calls are only valid after this clause)
    try {
        SelectParams(args.GetChainType());
    } catch (const std::exception& e) {
        tfm::format(std::cerr, "Error: %s\n", e.what());
        return EXIT_FAILURE;
    }

    return CONTINUE_EXECUTION;
}

//! Search a nonce whose CTA-SHA256 digest satisfies the header's work
//! requirements.
//!
//! BNG's proof of work is the CTAM digest of the header replayed against the
//! parent's CTAM state, not the header's own SHA256d hash (GIP-0003) — that
//! one is the block's identity and is never measured against the work target.
//! The digest is therefore not computable from header bytes alone, so the
//! search runs on the CTAM daemon, exactly as the node's own miner does
//! (src/node/ctam_miner.cpp). The daemon mines on its live trunk, which is the
//! right parent state precisely when the caller is extending the chain tip —
//! the only situation this command is for.
static int Grind(const std::vector<std::string>& args, std::string& strPrint)
{
    if (args.size() != 1) {
        strPrint = "Must specify block header to grind";
        return EXIT_FAILURE;
    }

    CBlockHeader header;
    if (!DecodeHexBlockHeader(header, args[0])) {
        strPrint = "Could not decode block header";
        return EXIT_FAILURE;
    }

    const CTAMClientOptions options{
        .base_url = gArgs.GetArg("-ctamresturl", DEFAULT_CTAM_REST_URL),
        .timeout_ms = DEFAULT_CTAM_TIMEOUT_MS,
    };

    std::optional<uint32_t> winning_nonce;
    try {
        const CtamHeaderMiningWork work{BuildCtamHeaderMiningWork(header)};
        // The header's own work fields are what a miner is asked to satisfy;
        // whether they are the ones consensus expects for this height is the
        // node's call, made in ContextualCheckBlockHeader once the block is
        // submitted, not this tool's.
        const CTAMDifficultyTriple difficulty{
            .energy_difficulty = header.nBits,
            .major_ctam_difficulty_context_size = header.nMajorWorkCtxSize,
            .minor_ctam_difficulty_rounds = header.nMinorWorkRounds,
        };
        const auto client{GetSharedCtamRestClient(options)};
        client->EnsureReadyForMining(difficulty);
        // Start a job and poll it, rather than one blocking MineCSHA256 call.
        // A search is unbounded in time while any single HTTP request must
        // not be: a blocking call reports a still-running search as a
        // connection timeout, which is both wrong and unrecoverable. Polling
        // bounds each request instead of the whole search, and is what the
        // node's miner does (src/node/ctam_miner.cpp).
        CtamRestClient::MiningJob job{client->StartMiningJob(
            work.work_bytes,
            work.nonce_offset,
            /*nonce_start=*/header.nNonce,
            /*nonce_end=*/std::numeric_limits<uint32_t>::max(),
            difficulty)};
        while (!job.IsTerminal()) {
            std::this_thread::sleep_for(std::chrono::milliseconds{100});
            job = client->GetMiningJob(job.job_id);
        }
        if (job.status != "completed") {
            strPrint = strprintf("CTAM mining job %s ended as %s: %s", job.job_id, job.status,
                                 job.error.value_or("no reason given"));
            return EXIT_FAILURE;
        }
        winning_nonce = job.winning_nonce;
    } catch (const std::exception& e) {
        strPrint = strprintf("CTAM proof of work failed against %s: %s", options.base_url, e.what());
        return EXIT_FAILURE;
    }

    if (!winning_nonce) {
        strPrint = "Could not satisfy difficulty target";
        return EXIT_FAILURE;
    }
    header.nNonce = *winning_nonce;

    DataStream ss{};
    ss << header;
    strPrint = HexStr(ss);
    return EXIT_SUCCESS;
}

MAIN_FUNCTION
{
    ArgsManager& args = gArgs;
    SetupEnvironment();

    try {
        int ret = AppInitUtil(args, argc, argv);
        if (ret != CONTINUE_EXECUTION) {
            return ret;
        }
    } catch (const std::exception& e) {
        PrintExceptionContinue(&e, "AppInitUtil()");
        return EXIT_FAILURE;
    } catch (...) {
        PrintExceptionContinue(nullptr, "AppInitUtil()");
        return EXIT_FAILURE;
    }

    const auto cmd = args.GetCommand();
    if (!cmd) {
        tfm::format(std::cerr, "Error: must specify a command\n");
        return EXIT_FAILURE;
    }

    int ret = EXIT_FAILURE;
    std::string strPrint;
    try {
        if (cmd->command == "grind") {
            ret = Grind(cmd->args, strPrint);
        } else {
            assert(false); // unknown command should be caught earlier
        }
    } catch (const std::exception& e) {
        strPrint = std::string("error: ") + e.what();
    } catch (...) {
        strPrint = "unknown error";
    }

    if (strPrint != "") {
        tfm::format(ret == 0 ? std::cout : std::cerr, "%s\n", strPrint);
    }

    return ret;
}
