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

#include <cstdio>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

static const int CONTINUE_EXECUTION=-1;

//! Same endpoint and timeout bitcoind's CTAM-backed miner defaults to, so a
//! grind run and the node it feeds share one daemon without extra arguments.
static const std::string DEFAULT_CTAM_REST_URL{"http://127.0.0.1:8080/"};
static constexpr int DEFAULT_CTAM_TIMEOUT_MS{30000};
//! Nonces per POST /mine call: small enough that one range finishes well inside
//! DEFAULT_CTAM_TIMEOUT_MS on the CTAM server.
static constexpr uint64_t GRIND_RANGE{256};

const TranslateFn G_TRANSLATION_FUN{nullptr};

static void SetupBitcoinUtilArgs(ArgsManager &argsman)
{
    SetupHelpOptions(argsman);

    argsman.AddArg("-version", "Print version and exit", ArgsManager::ALLOW_ANY, OptionsCategory::OPTIONS);
    argsman.AddArg("-ctamresturl=<url>", strprintf("Base URL of the CTAM server that computes proof of work for 'grind' (default: %s)", DEFAULT_CTAM_REST_URL), ArgsManager::ALLOW_ANY, OptionsCategory::OPTIONS);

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
//! BNG's proof of work is the CTAM digest of the header against the parent's
//! CTAM state, so the search runs on the CTAM server, one POST /mine nonce
//! range at a time, as the node's own miner does (src/node/ctam_miner.cpp).
//! The parent must be connected on that server. Nothing is connected here.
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
        // The header's own work fields are what a miner is asked to satisfy;
        // whether they are the ones consensus expects for this height is the
        // node's call, made in ContextualCheckBlockHeader once the block is
        // submitted, not this tool's.
        const auto client{GetSharedCtamRestClient(options)};
        const std::vector<unsigned char> bytes{SerializeCtamHeader(header)};
        uint64_t nonce{header.nNonce};
        while (!winning_nonce && nonce <= std::numeric_limits<uint32_t>::max()) {
            const uint32_t end{static_cast<uint32_t>(std::min<uint64_t>(nonce + GRIND_RANGE - 1, std::numeric_limits<uint32_t>::max()))};
            const auto mined{client->Mine(bytes, static_cast<uint32_t>(nonce), end)};
            if (mined.found) winning_nonce = mined.nonce;
            nonce = uint64_t{end} + 1;
        }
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
