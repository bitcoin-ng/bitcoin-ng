#!/bin/sh
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
#
# This script builds the C++ test_bitcoin binary and runs the C++ unit test
# suite (ctest) and/or the Python functional test suite, selectable via an
# optional mode argument.
#
# CTAM coverage is folded into both categories (CTAM mining is used by
# default everywhere now, so it is no longer a separate test category):
#   - cpp-unit-tests: almost every TestingSetup-derived unit test now mines
#     through CTAM too, and ctest invokes test_bitcoin once per suite as
#     separate processes with fixed args (no way to inject -ctamresturl per
#     test via ctest), so this script starts one CTAM daemon at the default
#     -ctamresturl (127.0.0.1:8080) before running ctest and stops it after.
#     ctam_rest_client_tests no longer has an opt-in -ctam flag at all — it's
#     registered exactly like every other suite and just runs as part of the
#     normal ctest pass, no longer reported as Skipped or invoked separately.
#   - functional-python-tests: every functional test needs a CTAM daemon to
#     mine blocks. By default (CTAM_SERVER_MODE=auto) the test framework
#     auto-provisions one CTAM daemon per node (see
#     test/ctam/ctam_server_bootstrap.py); set CTAM_SERVER_MODE=manual (or
#     pass --ctam-manual URL below) to instead point every node at a single
#     CTAM daemon you started yourself.
set -eu

SCRIPT_DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
BNG_REPO_ROOT="${BNG_REPO_ROOT:-${CTAM_REPO_ROOT:-$SCRIPT_DIR}}"
PYTHON_BIN="${PYTHON_BIN:-}"
BUILD_JOBS="${BUILD_JOBS:-4}"
TEST_BUILD_DIRS="${TEST_BUILD_DIRS:-build_all_test}"
FUNCTIONAL_BUILD_DIR="${FUNCTIONAL_BUILD_DIR:-${TEST_BUILD_DIRS%% *}}"
CTAM_SERVER_MODE="${CTAM_SERVER_MODE:-auto}"
CTAM_REST_URL="${CTAM_REST_URL:-}"
MODE="all"
MODE_EXPLICIT=""
# Extra arguments forwarded to the functional test_runner.py (test names and/or
# runner flags). Space-separated is safe here: test names never contain spaces.
FUNCTIONAL_ARGS=""

usage() {
	cat <<EOF
Usage:
  $(basename -- "$0") [--repo-root PATH] [--ctam-manual URL] [MODE] [TEST...]

MODE (default: all):
  all                      Run cpp-unit-tests then functional-python-tests
  cpp-unit-tests           Build and run the C++ ctest suite only
  functional-python-tests  Run the Python functional test suite only

TEST...:
  Anything left over is forwarded to the functional test_runner.py, so a run can
  be narrowed to one test instead of the whole suite. A path is accepted as well
  as a bare name -- the runner matches on the file name, so the leading
  test/functional/ (or a build dir's copy of it) is stripped. Naming a test with
  no MODE implies functional-python-tests, since the C++ suite is not a
  prerequisite of one functional test; write 'all' to run both anyway:
    $(basename -- "$0") ctam_node_isolation.py
    $(basename -- "$0") test/functional/ctam_node_isolation.py --nocleanup
  Runner flags (--nocleanup, -l DEBUG, --jobs N, ...) pass through untouched.

Environment:
  BNG_REPO_ROOT        Repo root to operate from (default: script directory)
  CTAM_REPO_ROOT       Legacy fallback for the repo root
  TEST_BUILD_DIRS      Space-separated build dirs to run ctest in (default: build_all_test)
  FUNCTIONAL_BUILD_DIR Build dir the functional test runner/config are read from (default: first entry of TEST_BUILD_DIRS)
  BUILD_JOBS           Parallel build jobs for cmake --build (default: 4)
  PYTHON_BIN           Python interpreter to use for pytest (default: python3 or python)
  CTAM_SERVER_MODE     auto (default) spawns one CTAM daemon per node; manual
                       expects CTAM_REST_URL to already be running and shares
                       it across every node (same effect as --ctam-manual)
  CTAM_REST_URL        CTAM daemon URL to use when CTAM_SERVER_MODE=manual
EOF
}

# test_runner.py identifies a test by its file name, not by a path, so accept
# the path form people actually type (or tab-complete) and hand the runner the
# name it wants. Flags are left exactly as given.
add_functional_arg() {
	case "$1" in
		-*) FUNCTIONAL_ARGS="$FUNCTIONAL_ARGS $1" ;;
		*/*.py) FUNCTIONAL_ARGS="$FUNCTIONAL_ARGS $(basename -- "$1")" ;;
		*) FUNCTIONAL_ARGS="$FUNCTIONAL_ARGS $1" ;;
	esac
}

find_python() {
	if [ -n "$PYTHON_BIN" ]; then
		command -v "$PYTHON_BIN" >/dev/null 2>&1 || return 1
		return 0
	fi

	if command -v python3 >/dev/null 2>&1; then
		PYTHON_BIN=python3
		return 0
	fi

	if command -v python >/dev/null 2>&1; then
		PYTHON_BIN=python
		return 0
	fi

	return 1
}

ensure_build_dir() {
	build_dir="$1"
	build_path="$BNG_REPO_ROOT/$build_dir"

	if [ ! -f "$build_path/CMakeCache.txt" ] || [ ! -f "$build_path/CTestTestfile.cmake" ]; then
		echo "Configuring $build_dir..."
		mkdir -p "$build_path"
		cmake -S "$BNG_REPO_ROOT" -B "$build_path"
	fi
}

build_tests() {
	build_dir="$1"
	build_path="$BNG_REPO_ROOT/$build_dir"

	echo "Rebuilding $build_dir..."
	cmake --build "$build_path" -j"$BUILD_JOBS"
}

run_ctest_dir() {
	build_dir="$1"
	echo "Running ctest in $build_dir..."
	ctest --test-dir "$BNG_REPO_ROOT/$build_dir" --output-on-failure
}

CTAM_CPP_PID=""
CTAM_CPP_STATE_DIR=""
CTAM_CPP_URL=""

# Almost every TestingSetup-derived cpp unit test now needs a live CTAM
# daemon reachable at the default -ctamresturl (127.0.0.1:8080): ctest
# invokes test_bitcoin once per suite as separate processes with fixed args,
# so there's no way to inject a custom -ctamresturl per test through ctest.
# One daemon on the default port, started before ctest runs and stopped
# after, covers every invocation (they run sequentially, not in parallel).
start_cpp_ctam_daemon() {
	if [ "$CTAM_SERVER_MODE" = "manual" ]; then
		CTAM_CPP_URL="$CTAM_REST_URL"
		echo "Using manual CTAM daemon at $CTAM_CPP_URL for the cpp unit test suite..."
		return
	fi

	if ! find_python; then
		echo "Neither python3 nor python is available; cpp unit tests needing CTAM will fail to connect" >&2
		return
	fi

	echo "Starting a temporary CTAM daemon for the cpp unit test suite..."
	bootstrap_out="$("$PYTHON_BIN" "$BNG_REPO_ROOT/test/ctam/ctam_server_bootstrap.py" --background --no-data-dir --port "${CPP_CTAM_PORT:-8080}" 2>&1)" || {
		echo "CTAM daemon unavailable; cpp unit tests needing CTAM will fail to connect. Details: $bootstrap_out" >&2
		return
	}
	CTAM_CPP_PID=$(printf '%s\n' "$bootstrap_out" | sed -n 's/.*PID=\([^ ]*\).*/\1/p')
	CTAM_CPP_URL=$(printf '%s\n' "$bootstrap_out" | sed -n 's/.*URL=\([^ ]*\).*/\1/p')
	CTAM_CPP_STATE_DIR=$(printf '%s\n' "$bootstrap_out" | sed -n 's/.*STATE_DIR=\([^ ]*\).*/\1/p')
	echo "CTAM daemon for cpp unit tests running at $CTAM_CPP_URL"
}

stop_cpp_ctam_daemon() {
	if [ -n "$CTAM_CPP_PID" ]; then
		kill "$CTAM_CPP_PID" 2>/dev/null || true
	fi
	if [ -n "$CTAM_CPP_STATE_DIR" ]; then
		rm -rf "$CTAM_CPP_STATE_DIR"
	fi
	CTAM_CPP_PID=""
	CTAM_CPP_STATE_DIR=""
}

run_cpp_unit_tests() {
	start_cpp_ctam_daemon
	cpp_status=0
	for build_dir in $TEST_BUILD_DIRS; do
		ensure_build_dir "$build_dir"
		build_tests "$build_dir"
		run_ctest_dir "$build_dir" || cpp_status=$?
	done
	stop_cpp_ctam_daemon
	return "$cpp_status"
}

run_functional_tests() {
	functional_dir="$BNG_REPO_ROOT/$FUNCTIONAL_BUILD_DIR/test/functional"
	runner="$functional_dir/test_runner.py"

	# cmake symlinks test/functional/* into the build dir at configure time, so
	# a build dir that was never configured -- or was configured before a test
	# file was added -- is missing the very file we were asked to run. Both are
	# fixed by (re-)configuring, which is cheap next to the test run itself.
	needs_configure=""
	if [ ! -f "$runner" ]; then
		needs_configure=1
	else
		for arg in $FUNCTIONAL_ARGS; do
			case "$arg" in
				-*) continue ;;
				*.py) script="$arg" ;;
				# The runner accepts a bare test name, so a newly added test
				# typed without its extension has to resolve here too --
				# otherwise the file exists in the repo, is missing from the
				# build dir, and the reconfigure that would link it never runs.
				*) script="$arg.py" ;;
			esac
			if [ -f "$BNG_REPO_ROOT/test/functional/$script" ] && [ ! -e "$functional_dir/$script" ]; then
				echo "$script is not in $FUNCTIONAL_BUILD_DIR yet; reconfiguring to pick it up..."
				needs_configure=1
				break
			fi
		done
	fi
	if [ -n "$needs_configure" ]; then
		echo "Configuring $FUNCTIONAL_BUILD_DIR..."
		mkdir -p "$BNG_REPO_ROOT/$FUNCTIONAL_BUILD_DIR"
		cmake -S "$BNG_REPO_ROOT" -B "$BNG_REPO_ROOT/$FUNCTIONAL_BUILD_DIR"
	fi

	if [ ! -f "$runner" ]; then
		echo "Functional test runner not found under $BNG_REPO_ROOT/$FUNCTIONAL_BUILD_DIR" >&2
		exit 1
	fi

	# The functional suite drives real bitcoind processes, so a configured but
	# unbuilt tree would fail one node startup at a time instead of saying why.
	if [ ! -x "$BNG_REPO_ROOT/$FUNCTIONAL_BUILD_DIR/bin/bitcoind" ]; then
		build_tests "$FUNCTIONAL_BUILD_DIR"
	fi

	if ! find_python; then
		echo "Neither python3 nor python is available; cannot run the functional suite." >&2
		exit 127
	fi

	# Unquoted on purpose: FUNCTIONAL_ARGS is a list of whitespace-separated
	# test names and runner flags that must reach the runner as separate words.
	echo "Running functional tests with $PYTHON_BIN...${FUNCTIONAL_ARGS:+ ($FUNCTIONAL_ARGS)}"
	# shellcheck disable=SC2086
	"$PYTHON_BIN" "$runner" $FUNCTIONAL_ARGS
}

if [ ! -d "$BNG_REPO_ROOT" ]; then
	echo "BNG repo not found at: $BNG_REPO_ROOT" >&2
	exit 1
fi

while [ $# -gt 0 ]; do
	case "$1" in
		-h|--help|help)
			usage
			exit 0
			;;
		--repo-root)
			BNG_REPO_ROOT="${2:-}"
			shift 2
			;;
		--ctam-manual)
			CTAM_SERVER_MODE="manual"
			CTAM_REST_URL="${2:-}"
			shift 2
			;;
		all|cpp-unit-tests|functional-python-tests)
			MODE="$1"
			MODE_EXPLICIT=1
			shift
			;;
		--)
			shift
			while [ $# -gt 0 ]; do
				add_functional_arg "$1"
				shift
			done
			;;
		*)
			add_functional_arg "$1"
			shift
			;;
	esac
done

if [ -n "$FUNCTIONAL_ARGS" ]; then
	if [ "$MODE" = "cpp-unit-tests" ]; then
		echo "cpp-unit-tests takes no test arguments (got:$FUNCTIONAL_ARGS)" >&2
		usage >&2
		exit 2
	fi
	# Naming a functional test is a request to run that test, so don't make the
	# whole C++ suite a prerequisite of it; say so rather than silently
	# narrowing what the default mode means.
	if [ "$MODE" = "all" ] && [ -z "$MODE_EXPLICIT" ]; then
		echo "Test arguments given, so running functional-python-tests only (pass 'all' explicitly to also run the C++ suite)."
		MODE="functional-python-tests"
	fi
fi

if [ ! -d "$BNG_REPO_ROOT" ]; then
	echo "BNG repo not found at: $BNG_REPO_ROOT" >&2
	exit 1
fi

if [ "$CTAM_SERVER_MODE" = "manual" ] && [ -z "$CTAM_REST_URL" ]; then
	echo "CTAM_SERVER_MODE=manual requires CTAM_REST_URL (or --ctam-manual URL) to be set" >&2
	exit 2
fi
export CTAM_SERVER_MODE
export CTAM_REST_URL

cd "$BNG_REPO_ROOT"

echo "BNG repo root: $BNG_REPO_ROOT"
echo "CTAM server mode: $CTAM_SERVER_MODE${CTAM_REST_URL:+ ($CTAM_REST_URL)}"

case "$MODE" in
	all)
		run_cpp_unit_tests
		run_functional_tests
		;;
	cpp-unit-tests)
		run_cpp_unit_tests
		;;
	functional-python-tests)
		run_functional_tests
		;;
esac
