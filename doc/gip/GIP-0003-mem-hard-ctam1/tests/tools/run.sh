#!/bin/sh
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
#
# One run of one suite, recorded for a report.
#
#   run.sh unit                 every ctest suite, serially, against one ctam server per chain type
#   run.sh functional [ARGS...] test_runner.py; ARGS pass through (-j N, test names)
#
# Writes reports/data/<RUN>-<suite>.tsv and prints the run id, the commits of
# both repositories and the statistics. Raw logs stay in WORK_DIR (default: a
# temporary directory), which is printed; they are not copied into the tree.
set -eu

TESTS_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
BNG_ROOT="$(git -C "$TESTS_DIR" rev-parse --show-toplevel)"
CTAM_ROOT="${CTAM_REPO_ROOT:-$BNG_ROOT/../../ctam}"
BUILD_DIR="${BUILD_DIR:-$BNG_ROOT/build_all_test}"
SUITE="${1:?usage: run.sh unit|functional [ARGS...]}"; shift
RUN="$(date '+%Y-%m-%d-%H%M')"
WORK_DIR="${WORK_DIR:-$(mktemp -d "${TMPDIR:-/tmp}/bng-tests-$RUN-XXXX")}"
OUT="$TESTS_DIR/reports/data/$RUN-$SUITE.tsv"
PYTHON="${PYTHON_BIN:-python3}"
mkdir -p "$WORK_DIR"

echo "run:   $RUN $SUITE"
echo "bng:   $(git -C "$BNG_ROOT" rev-parse --short HEAD)$(git -C "$BNG_ROOT" diff --quiet -- src test || echo ' + working tree')"
echo "ctam:  $(git -C "$CTAM_ROOT" rev-parse --short HEAD) $(git -C "$CTAM_ROOT" branch --show-current)"
echo "logs:  $WORK_DIR"
start=$(date +%s)

case "$SUITE" in
unit)
	boot="$("$PYTHON" "$BNG_ROOT/test/ctam/ctam_server_bootstrap.py" --background --no-data-dir --all-chains)"
	pids=$(printf '%s\n' "$boot" | sed -n 's/.*PID=\([^ ]*\).*/\1/p' | tr '\n' ' ')
	trap 'kill $pids 2>/dev/null || true' EXIT
	ctest --test-dir "$BUILD_DIR" --timeout 900 --output-on-failure --test-output-size-failed 8000000 \
		--output-junit "$WORK_DIR/unit.xml" > "$WORK_DIR/ctest.log" 2>&1 || true
	"$PYTHON" "$TESTS_DIR/tools/overview.py" unit --junit "$WORK_DIR/unit.xml" --out "$OUT"
	;;
functional)
	mkdir -p "$WORK_DIR/tmp"
	"$PYTHON" "$BUILD_DIR/test/functional/test_runner.py" --resultsfile "$WORK_DIR/results.csv" \
		--tmpdirprefix "$WORK_DIR/tmp" "$@" > "$WORK_DIR/runner.log" 2>&1 || true
	if [ ! -s "$WORK_DIR/results.csv" ]; then
		echo "no results: the runner stopped before any test; see $WORK_DIR/runner.log" >&2
		tail -5 "$WORK_DIR/runner.log" >&2
		exit 1
	fi
	"$PYTHON" "$TESTS_DIR/tools/overview.py" functional --csv "$WORK_DIR/results.csv" \
		--tmpdir "$(ls -d "$WORK_DIR"/tmp/test_runner_* | head -1)" --out "$OUT"
	# A test that needs two searches at once on one server shows here: the
	# node gives up a search the server answers with already-mining.
	echo "already-mining: $(grep -rl 'already-mining' "$WORK_DIR"/tmp 2>/dev/null | sed 's#.*/test_runner_[^/]*/\([^/]*\)/.*#\1#' | sort -u | wc -l | tr -d ' ') test(s)"
	;;
*)
	echo "unknown suite: $SUITE" >&2; exit 2 ;;
esac

echo "time:  $(( $(date +%s) - start )) s"
echo "data:  $OUT"
prev="$(ls "$TESTS_DIR"/reports/data/*-"$SUITE".tsv | grep -v "$RUN" | tail -1 || true)"
"$PYTHON" "$TESTS_DIR/tools/overview.py" stats "$OUT" ${prev:+--previous "$prev"}
