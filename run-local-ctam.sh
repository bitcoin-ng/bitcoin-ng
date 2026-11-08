#!/bin/sh
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
#
# Start a CTAM server for a local regtest node, in the foreground, until Ctrl+C.
#
# The server is started by test/ctam/ctam_server_bootstrap.py, as the test
# suites start it: the Rust binary of the ctam repo (or CTAM_SERVER_BIN), with
# regtest's genesis header and seed blob. Its snapshots stay in
# CTAM_STATE_PATH across restarts.
#
# Environment:
#   CTAM_REPO_ROOT   ctam checkout (default: the bootstrap's sibling autodetect)
#   CTAM_SERVER_BIN  ctam binary to run instead of the repo's target/release/ctam
#   CTAM_STATE_PATH  snapshot directory (default: $TMPDIR/ctam-bng-state)
#   CTAM_PORT        port (default: 8080)
set -eu

SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
CTAM_STATE_PATH="${CTAM_STATE_PATH:-${TMPDIR:-/tmp}/ctam-bng-state}"
CTAM_PORT="${CTAM_PORT:-8080}"
PYTHON_BIN="${PYTHON_BIN:-python3}"

exec "$PYTHON_BIN" "$SCRIPT_DIR/test/ctam/ctam_server_bootstrap.py" \
	--port "$CTAM_PORT" \
	--state-dir "$CTAM_STATE_PATH" \
	${CTAM_REPO_ROOT:+--repo-root "$CTAM_REPO_ROOT"}
