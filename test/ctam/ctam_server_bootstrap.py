#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Shared CTAM daemon bootstrap.

Locates the sibling `ctam` repo, builds it if needed, spawns a REST-serving
instance on a given host/port, waits for it to become healthy, and tears it
down. This is the single place that knows how to start a CTAM daemon; it is
used by:

- test_framework.py, which auto-provisions one CTAM daemon per node by
  default (see BitcoinTestFramework.ctam_auto_provision / CTAM_SERVER_MODE).
- ctam_mining_flows.py and interface_ctam_rest_mining.py, which manage their
  own daemon lifecycle for CTAM-specific scenario testing and opt out of the
  framework's auto-provisioning.

It can also be run directly to start a CTAM server for manual/local use:

    python3 test/ctam/ctam_server_bootstrap.py --port 8080

which is what CTAM_SERVER_MODE=manual expects a developer to have done ahead
of time (see run-all-tests.sh).
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from urllib.error import HTTPError, URLError
from urllib.request import Request, urlopen

DEFAULT_HOST = "127.0.0.1"
DEFAULT_PORT = 8080
CTAM_REPO_ROOT_ENV = "CTAM_REPO_ROOT"

# CTAM's own default is 288 (Core's MIN_BLOCKS_TO_KEEP, two days at a 10-minute
# target). Regtest used to keep a 16-entry window on the argument that the retarget
# period here is 4 blocks and the week is 8, so nMajorWorkCtxSize can move on nearly
# every block, max_backing_drift_bits would truncate the journal anyway, and a longer
# runway bought nothing a functional test used.
#
# That last clause stopped being true when a block's id became its CTA-SHA256 digest.
# The Python framework now derives ids through the daemon (see
# test_framework/ctam_block_solver.py), and deriving one for a header whose parent is
# not the trunk tip means rewinding to that parent first. A test that asks about a
# block it saw earlier — `wait_for_block()` re-reading a stale `last_message` is the
# common shape — asks for a rewind as deep as the chain has grown since. At 16 that
# fails with `rewind-history-unavailable` on chains of a few dozen blocks.
#
# Tests must still assert against rewind_usable_depth from /status, never against this
# number. See add-block-height-into-header.md sections 4.1 and 4.3.
REGTEST_REWIND_HISTORY_DEPTH = 288


class CtamUnavailable(Exception):
    """Raised when the sibling CTAM repo/binary/cargo isn't available or the
    daemon fails to start."""


def find_ctam_repo() -> Path:
    # test/ctam/ctam_server_bootstrap.py -> parents[2] is the BNG repo root
    # (.../bng/bng-<branch>); the sibling `ctam` repo lives at
    # .../bng/../ctam by convention, i.e. two levels above that.
    default_repo = Path(__file__).resolve().parents[4] / "ctam"
    return Path(os.environ.get(CTAM_REPO_ROOT_ENV, default_repo))


# Which cargo profiles to look in, best first. A release daemon is worth
# preferring by a wide margin: every block in every test is mined through CTAM,
# and a debug build of a hashing workload runs an order of magnitude slower —
# slow enough that `generate(98)` in one call overruns the 30s RPC timeout.
# Set CTAM_PROFILE=debug to pin the old behaviour when debugging the daemon.
CTAM_PROFILE_ENV = "CTAM_PROFILE"
CTAM_PROFILES = ("release", "debug")


def ctam_profiles() -> tuple[str, ...]:
    pinned = os.environ.get(CTAM_PROFILE_ENV)
    return (pinned,) if pinned else CTAM_PROFILES


def ctam_binary_path(repo: Path) -> Path:
    """The best already-built ctam binary, or where the preferred one would go."""
    profiles = ctam_profiles()
    for profile in profiles:
        candidate = repo / "target" / profile / "ctam"
        if candidate.exists() and os.access(candidate, os.X_OK):
            return candidate
    return repo / "target" / profiles[0] / "ctam"


def check_ctam_available(repo: Path | None = None) -> Path:
    """Return repo if the CTAM repo/toolchain looks usable; raise CtamUnavailable otherwise."""
    repo = repo or find_ctam_repo()
    if not repo.is_dir():
        raise CtamUnavailable(f"CTAM repo not found at {repo}")
    binary = ctam_binary_path(repo)
    if shutil.which("cargo") is None and not (binary.exists() and os.access(binary, os.X_OK)):
        raise CtamUnavailable("cargo or a built ctam binary is required")
    return repo


def ensure_ctam_binary(repo: Path) -> Path:
    """Build the ctam binary once via `cargo build` if it isn't already present."""
    binary = ctam_binary_path(repo)
    if binary.exists() and os.access(binary, os.X_OK):
        return binary
    if shutil.which("cargo") is None:
        raise CtamUnavailable(f"ctam binary missing at {binary} and cargo is not on PATH")
    build = ["cargo", "build", "--manifest-path", str(repo / "Cargo.toml")]
    if binary.parent.name == "release":
        build.append("--release")
    subprocess.run(build, check=True)
    return binary


def port_in_use(host: str, port: int) -> bool:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.settimeout(0.25)
        return sock.connect_ex((host, port)) == 0


def ctam_command(repo: Path, state_path: str, port: int,
                 rewind_history_depth: int = REGTEST_REWIND_HISTORY_DEPTH) -> list[str]:
    args = [
        "--serve", "rest", "--state-path", state_path, "--port", str(port),
        "--rewind-history-depth", str(rewind_history_depth),
    ]
    binary = ctam_binary_path(repo)
    if binary.exists() and os.access(binary, os.X_OK):
        return [str(binary), *args]
    run = ["cargo", "run", "--manifest-path", str(repo / "Cargo.toml")]
    if binary.parent.name == "release":
        run.append("--release")
    return [*run, "--", *args]


def ctam_request(url: str, path: str, payload=None, *, method: str | None = None):
    """Minimal CTAM REST call for tests that only need to observe a daemon.

    ctam_mining_flows.py and interface_ctam_rest_mining.py each carry a full
    CtamRestClient because they drive mining jobs, branches and rewinds. Tests
    that only read /status or replay one message don't need any of that, so
    they use this instead of growing a third copy of that client.
    """
    base = url if url.endswith("/") else f"{url}/"
    data = None
    headers = {}
    if payload is not None:
        data = json.dumps(payload).encode("utf-8")
        headers["content-type"] = "application/json"
    request = Request(base + path, data=data, headers=headers,
                      method=method or ("POST" if data is not None else "GET"))
    with urlopen(request, timeout=10) as response:
        return json.loads(response.read().decode("utf-8"))


def ctam_status(url: str):
    """GET /status for the daemon at url."""
    return ctam_request(url, "status")


def ctam_cta_sha256(url: str, *, payload_hex: str, energy_difficulty: int,
                    context_size: int, injection_rounds: int, keep_branch: bool = False):
    """POST /crypto/cta_sha256 -- the same non-mutating replay bitcoind's
    CtamMiningBackend::VerifyHeader() performs with keep_branch=false."""
    return ctam_request(url, "crypto/cta_sha256", {
        "payload_hex": payload_hex,
        "energy_difficulty": energy_difficulty,
        "context_size_difficulty": context_size,
        "injection_rounds_difficulty": injection_rounds,
        "keep_branch": keep_branch,
    })


def wait_for_health(url: str, retries: int = 80, delay: float = 0.25,
                    process: subprocess.Popen | None = None) -> bool:
    """Poll url/health until it answers ok, or until process (if given) dies.

    Pass `process` whenever the caller spawned the daemon: a healthy /health
    only proves *someone* is listening on that port, and a daemon that died on
    startup (e.g. AddrInUse against a leftover daemon) would otherwise look
    like a successful start, with every node silently wired to the squatter.
    """
    health_url = url if url.endswith("/") else f"{url}/"
    health_url += "health"
    for _ in range(retries):
        if process is not None and process.poll() is not None:
            return False
        try:
            with urlopen(Request(health_url, method="GET"), timeout=5) as response:
                body = json.loads(response.read().decode("utf-8"))
                if isinstance(body, dict) and body.get("test") == "ok":
                    return True
        except (HTTPError, URLError, TimeoutError, ValueError):
            pass
        time.sleep(delay)
    return False


class CtamServer:
    """A CTAM REST daemon instance spawned and owned by the caller.

    state_dir is a plain path (from tempfile.mkdtemp), not a
    TemporaryDirectory object: the latter's GC-triggered cleanup would delete
    the directory out from under the daemon process if a CLI caller exits
    without calling stop() (see --background), since the daemon is a
    separate child process that outlives its parent.
    """

    def __init__(self, process: subprocess.Popen, url: str, log_path: Path, log_file,
                 state_dir: str, remove_state_on_stop: bool):
        self.process = process
        self.url = url
        self.log_path = log_path
        self.state_dir = state_dir
        self._log_file = log_file
        self._remove_state_on_stop = remove_state_on_stop

    def stop(self) -> None:
        if self.process.poll() is None:
            self.process.send_signal(signal.SIGINT)
            try:
                self.process.wait(timeout=2)
            except subprocess.TimeoutExpired:
                self.process.terminate()
                try:
                    self.process.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    self.process.kill()
        self._log_file.close()
        if self._remove_state_on_stop:
            shutil.rmtree(self.state_dir, ignore_errors=True)


def start_ctam_server(*, host: str = DEFAULT_HOST, port: int = DEFAULT_PORT,
                       repo: Path | None = None, ready_retries: int = 80,
                       state_dir: str | Path | None = None,
                       rewind_history_depth: int = REGTEST_REWIND_HISTORY_DEPTH) -> CtamServer:
    """Build (if needed) and spawn a CTAM REST daemon on host:port; block until healthy.

    Raises CtamUnavailable if the repo/toolchain is missing or the daemon
    doesn't become healthy in time.
    """
    repo = check_ctam_available(repo)
    ensure_ctam_binary(repo)

    # Refuse to start on an occupied port instead of racing for it. The daemon
    # would panic with AddrInUse while the squatter kept answering /health, so
    # the caller would get back a CtamServer wrapping a dead process and its
    # node would quietly share the squatter's trunk -- the exact cross-node
    # state leak ctam_node_isolation.py exists to rule out. Orphaned daemons
    # (PPID 1) outliving a killed test run are the usual cause.
    if port_in_use(host, port):
        raise CtamUnavailable(
            f"port {port} on {host} is already in use, most likely by a leftover CTAM daemon "
            f"from an earlier run. Inspect with `lsof -nP -iTCP:{port} -sTCP:LISTEN` and kill it."
        )

    remove_state_on_stop = state_dir is None
    if state_dir is None:
        state_dir = tempfile.mkdtemp(prefix="ctam-state-")
    else:
        state_dir = str(state_dir)
        Path(state_dir).mkdir(parents=True, exist_ok=True)
    log_path = Path(state_dir) / "ctam_server.log"
    url = f"http://{host}:{port}/"
    command = ctam_command(repo, state_dir, port, rewind_history_depth)
    env = os.environ.copy()
    env.setdefault("RUST_LOG", "info")

    # Append, not truncate. A state directory outlives the daemon that made it
    # (ctam_restart_coordination.py restarts a daemon on the same state dir
    # several times in one test), and truncating here would leave only the last
    # incarnation's log -- discarding exactly the history needed to explain why
    # a later start came back on the wrong trunk.
    log_file = open(log_path, "ab")
    log_file.write(f"=== ctam daemon starting: {' '.join(command)}\n".encode())
    log_file.flush()
    process = subprocess.Popen(command, cwd=str(repo), env=env, stdout=log_file, stderr=subprocess.STDOUT)

    if not wait_for_health(url, retries=ready_retries, process=process):
        process.terminate()
        try:
            process.wait(timeout=2)
        except subprocess.TimeoutExpired:
            process.kill()
        log_file.flush()
        log_file.close()
        log_tail = log_path.read_text(encoding="utf-8", errors="replace").splitlines()[-20:]
        if remove_state_on_stop:
            shutil.rmtree(state_dir, ignore_errors=True)
        raise CtamUnavailable(
            f"CTAM server failed to start on {url}. command={' '.join(command)}\n"
            f"Last log lines:\n" + "\n".join(log_tail)
        )

    _require_supported_ctam(url)

    return CtamServer(process, url, log_path, log_file, state_dir, remove_state_on_stop)


#: The CTAM release that replaced `trunk_key` with a chained `trunk_hash`
#: (CTAM-0008). Both the wire contract and the on-disk format changed and there
#: is no negotiation path, so an older server is simply the wrong server.
CTAM_MIN_VERSION = (0, 7, 0)


def _require_supported_ctam(url: str) -> None:
    """Fail loudly, and in these words, if the server is too old.

    Without this the first symptom is a KeyError on 'trunk_hash' somewhere deep
    inside a test, which reads as a framework bug rather than as "you are
    running a stale CTAM binary". `cargo build` reuses whatever is in
    target/release, so a stale binary is the easy mistake here.
    """
    status = ctam_status(url)
    raw = str(status.get("ctam_version", ""))
    try:
        parsed = tuple(int(part) for part in raw.split(".")[:3])
    except ValueError:
        parsed = ()
    if len(parsed) < 3 or parsed < CTAM_MIN_VERSION:
        wanted = ".".join(str(part) for part in CTAM_MIN_VERSION)
        raise CtamUnavailable(
            f"CTAM server at {url} reports version {raw or '<unparseable>'}, but this tree "
            f"requires >= {wanted} (CTAM-0008 renamed trunk_key to a chained trunk_hash and "
            f"bumped the on-disk format). Rebuild the ctam repo, and delete any state "
            f"directory written by an older server -- format 6 refuses to load earlier ones."
        )
    if "trunk_hash" not in status or "seed_empty_trunk" not in status:
        raise CtamUnavailable(
            f"CTAM server at {url} reports version {raw} but /status is missing "
            f"trunk_hash and/or seed_empty_trunk; the node cannot compute S0 without them."
        )


def _main() -> int:
    parser = argparse.ArgumentParser(description="Start a CTAM REST daemon for manual/local use.")
    parser.add_argument("--host", default=DEFAULT_HOST)
    parser.add_argument("--port", type=int, default=DEFAULT_PORT)
    parser.add_argument("--repo-root", help="Path to the sibling ctam repo (default: CTAM_REPO_ROOT env or sibling autodetect)")
    parser.add_argument("--rewind-history-depth", type=int, default=REGTEST_REWIND_HISTORY_DEPTH,
                         help=f"Rewind journal depth passed to the daemon (default: {REGTEST_REWIND_HISTORY_DEPTH}, "
                              "the regtest window; CTAM's own default is 288)")
    parser.add_argument("--background", action="store_true",
                         help="Start, wait until healthy, print 'PID=.. URL=.. STATE_DIR=.. LOG=..' and exit "
                              "immediately instead of blocking on Ctrl+C. The daemon keeps running as a "
                              "detached child process; the caller is responsible for killing PID and "
                              "removing STATE_DIR when done (used by run-all-tests.sh).")
    args = parser.parse_args()

    repo = Path(args.repo_root) if args.repo_root else None
    try:
        server = start_ctam_server(host=args.host, port=args.port, repo=repo,
                                   rewind_history_depth=args.rewind_history_depth)
    except CtamUnavailable as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    if args.background:
        print(f"PID={server.process.pid} URL={server.url} STATE_DIR={server.state_dir} LOG={server.log_path}")
        return 0

    print(f"CTAM server running at {server.url} (log: {server.log_path})")
    print("Press Ctrl+C to stop.")
    try:
        while server.process.poll() is None:
            time.sleep(0.5)
    except KeyboardInterrupt:
        pass
    finally:
        server.stop()
    return 0


if __name__ == "__main__":
    sys.exit(_main())
