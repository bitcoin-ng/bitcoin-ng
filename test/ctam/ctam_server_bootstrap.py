#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Shared CTAM server bootstrap.

Starts the ctam 1.0 server from the sibling `ctam` repo on a given host/port
for regtest, waits for it to become healthy, and tears it down. This is the
single place that knows how to start a CTAM server; test_framework.py uses it
to provision one CTAM server per node.

It can also be run directly to start a CTAM server for manual/local use:

    python3 test/ctam/ctam_server_bootstrap.py --port 8080

The server is the Rust `ctam` binary, `target/release/ctam` of the ctam repo
(`cargo build --release` there), or the one `CTAM_SERVER_BIN` names. It runs at
the floor width n = 27 with the seed blob whose SHA-256 is the chain
parameters' `ctam_resize_seed_blob_sha256`. The blob is B_0, the state genesis
is hashed against, as the chain parameters' `ctam_init_b0_with_random_blob_seed
= true` says. See
doc/gip/GIP-0003-dual-mining-difficulty/architecture/17-ctam-1-client.md.
"""

from __future__ import annotations

import argparse
import hashlib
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
CTAM_SEED_BLOB_ENV = "CTAM_SEED_BLOB"
CTAM_SERVER_BIN_ENV = "CTAM_SERVER_BIN"

#: The floor width, and the only width regtest runs at.
CTAM_N = 27
#: Blocks per big period when a regtest test sets its epoch: 6 has the prime
#: factors 3 and 2 of mainnet's 144, so the server's XOR tree takes the same
#: shape. The epoch must be a multiple of it.
REGTEST_BIG_PERIOD_BLOCKS = 6
#: `ctam_resize_seed_blob_sha256` in src/kernel/chainparams.cpp, the same on every network.
SEED_BLOB_SHA256 = "b3f09ab7f70f41be49037cb9bf9901ce45066e66b59e2590e5bb06d74edf63e1"
#: Regtest's genesis header, nNonce first; its hash against B_0 is regtest's
#: hashGenesisBlock in src/kernel/chainparams.cpp.
REGTEST_GENESIS_HEADER = (
    "00000000010000000000000000000000000000000000000000000000000000000000000000000000"
    "92d564a1b2aa736e192979a3b59716f4563231815bc86ea8108824dc180578d40000000000000000"
    "00000000000000000000000000000000000000000000000000f94c5fffff7f201b001000000000"
)
#: Mainnet's genesis header; its hash against B_0 is its hashGenesisBlock.
MAIN_GENESIS_HEADER = (
    "80610000010000000000000000000000000000000000000000000000000000000000000000000000"
    "92d564a1b2aa736e192979a3b59716f4563231815bc86ea8108824dc180578d40000000000000000"
    "000000000000000000000000000000000000000000000000c0627369ffff001f1b001000000000"
)
#: Testnet3's genesis header; its hash against B_0 is its hashGenesisBlock.
TESTNET3_GENESIS_HEADER = (
    "aab80100010000000000000000000000000000000000000000000000000000000000000000000000"
    "92d564a1b2aa736e192979a3b59716f4563231815bc86ea8108824dc180578d40000000000000000"
    "000000000000000000000000000000000000000000000000fc627369ffff001f1b001000000000"
)
#: The genesis header of each network a server can be started for, keyed by
#: the node's chain name. A network is listed once its genesis block is mined
#: for the CTA-SHA256 identity: the server refuses a genesis header whose
#: digest misses its own nBits, and the node refuses a server whose genesis
#: is not its hashGenesisBlock.
GENESIS_HEADERS = {
    "main": MAIN_GENESIS_HEADER,
    "test": TESTNET3_GENESIS_HEADER,
    "regtest": REGTEST_GENESIS_HEADER,
}


#: The port of each chain type's server in the C++ unit suite, as
#: `CtamTestServerPort` in src/test/util/setup_common.cpp assigns them.
UNIT_TEST_PORTS = {
    "regtest": 8080,
    "main": 8081,
    "test": 8082,
    "testnet4": 8083,
    "signet": 8084,
}


class CtamUnavailable(Exception):
    """Raised when the sibling CTAM repo or seed blob isn't available, or the
    server fails to start."""


class CtamNoGenesis(Exception):
    """Raised for a network with no genesis header in GENESIS_HEADERS. Not a
    CtamUnavailable: the server is there, the network's genesis is not."""


#: Upstream public networks BNG keeps as Bitcoin defines them until its own
#: public test network exists (doc/gip/GIP-0008-bng-public-test-network).
#: Their genesis is not mined for the CTA-SHA256 identity, and tests that need
#: a server on one of them are skipped, not failed.
DEFERRED_NETWORKS = {
    "signet": "GIP-0008",
    "testnet4": "GIP-0008",
}


class CtamDeferredNetwork(CtamNoGenesis):
    """Raised for a network in DEFERRED_NETWORKS: a test needing it is skipped."""


def genesis_header(chain: str) -> str:
    """The genesis header a server for `chain` starts from; raise CtamNoGenesis without one."""
    header = GENESIS_HEADERS.get(chain or "main")
    if header is None and chain in DEFERRED_NETWORKS:
        raise CtamDeferredNetwork(
            f"{chain} is an upstream public network, deferred to {DEFERRED_NETWORKS[chain]}: "
            f"no CTAM server is started for it until BNG's own public test network replaces it"
        )
    if header is None:
        raise CtamNoGenesis(
            f"no CTAM genesis header for {chain or 'main'}: its genesis block is not mined for the "
            f"CTA-SHA256 identity yet, so no server can start for it (networks with one: "
            f"{', '.join(sorted(GENESIS_HEADERS))})"
        )
    return header


def find_ctam_repo() -> Path:
    # test/ctam/ctam_server_bootstrap.py -> parents[2] is the BNG repo root
    # (.../bng/bng-<branch>); the sibling `ctam` repo lives at
    # .../bng/../ctam by convention, i.e. two levels above that.
    default_repo = Path(__file__).resolve().parents[4] / "ctam"
    return Path(os.environ.get(CTAM_REPO_ROOT_ENV, default_repo))


def find_seed_blob(repo: Path) -> Path:
    return Path(os.environ.get(CTAM_SEED_BLOB_ENV, repo / "minrndseed.blob"))


def find_server_binary(repo: Path) -> Path | None:
    """The Rust server binary: CTAM_SERVER_BIN, else the repo's release build; None when neither exists."""
    value = os.environ.get(CTAM_SERVER_BIN_ENV)
    binary = Path(value) if value else repo / "target" / "release" / "ctam"
    return binary if binary.is_file() else None


def check_ctam_available(repo: Path | None = None) -> Path:
    """Return repo if a CTAM server and the seed blob are usable; raise CtamUnavailable otherwise."""
    repo = repo or find_ctam_repo()
    if find_server_binary(repo) is None:
        raise CtamUnavailable(
            f"the ctam binary was not found at {repo / 'target' / 'release' / 'ctam'}; build it with "
            f"`cargo build --release` there, or set {CTAM_SERVER_BIN_ENV} or {CTAM_REPO_ROOT_ENV}"
        )
    blob = find_seed_blob(repo)
    if not blob.is_file():
        raise CtamUnavailable(f"seed blob not found at {blob}; set {CTAM_SEED_BLOB_ENV}")
    with open(blob, "rb") as f:
        digest = hashlib.file_digest(f, "sha256").hexdigest()
    if digest != SEED_BLOB_SHA256:
        raise CtamUnavailable(f"seed blob {blob} has SHA-256 {digest}, expected {SEED_BLOB_SHA256}")
    return repo


def port_in_use(host: str, port: int) -> bool:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.settimeout(0.25)
        return sock.connect_ex((host, port)) == 0


def ctam_command(repo: Path, state_dir: str, host: str, port: int, data_dir: bool = True,
                 chain: str = "regtest", epoch_blocks: int | None = None) -> list[str]:
    binary = find_server_binary(repo)
    if binary is None:
        raise CtamUnavailable(f"the ctam binary was not found; set {CTAM_SERVER_BIN_ENV}")
    command = [
        str(binary),
        "--n", str(CTAM_N),
        "--blob", str(find_seed_blob(repo)),
        "--genesis-header", genesis_header(chain),
        "--host", host, "--port", str(port), "--quiet",
    ]
    if epoch_blocks is not None:
        command += ["--epoch", str(epoch_blocks), "--big-period", str(REGTEST_BIG_PERIOD_BLOCKS)]
    if data_dir:
        command += ["--data-dir", state_dir]
    return command


def ctam_request(url: str, path: str, payload=None, *, method: str | None = None):
    """One CTAM REST call, for tests that observe a server directly."""
    base = url if url.endswith("/") else f"{url}/"
    data = None
    headers = {}
    if payload is not None:
        data = json.dumps(payload).encode("utf-8")
        headers["content-type"] = "application/json"
    request = Request(base + path, data=data, headers=headers,
                      method=method or ("POST" if data is not None else "GET"))
    with urlopen(request, timeout=30) as response:
        return json.loads(response.read().decode("utf-8"))


class CtamRefused(Exception):
    """A ctam route answered with an error: `status`, and the `code` and body it carried."""

    def __init__(self, status: int, body: dict):
        super().__init__(f"{status} {body.get('code')}: {body.get('error')}")
        self.status = status
        self.code = body.get("code")
        self.body = body


def ctam_call(url: str, path: str, payload=None, *, method: str | None = None):
    """One ctam REST call; an error answer raises CtamRefused with its code."""
    try:
        return ctam_request(url, path, payload, method=method)
    except HTTPError as exc:
        raw = exc.read().decode("utf-8", errors="replace")
        try:
            body = json.loads(raw)
        except ValueError:
            body = {"error": raw}
        raise CtamRefused(exc.code, body) from None


def ctam_info(url: str):
    """GET /info for the server at url."""
    return ctam_call(url, "info")


def ctam_blocks(url: str):
    """GET /blocks: the block and branch counts and the tips, highest first."""
    return ctam_call(url, "blocks")


def ctam_context(url: str, block_hash: str):
    """GET /blocks/{hash}/context, or None when the block is not connected."""
    try:
        return ctam_call(url, f"blocks/{block_hash}/context")
    except CtamRefused as exc:
        if exc.status == 404:
            return None
        raise


def ctam_connect(url: str, header_hex: str):
    """POST /blocks/connect; a refusal raises CtamRefused."""
    return ctam_call(url, "blocks/connect", {"header_hex": header_hex})


def ctam_mine(url: str, header_hex: str, nonce_start: int, nonce_end: int):
    """POST /mine over [nonce_start, nonce_end]; a refusal raises CtamRefused."""
    return ctam_call(url, "mine", {"header_hex": header_hex,
                                   "nonce_start": nonce_start, "nonce_end": nonce_end})


def ctam_reset(url: str):
    """POST /admin/reset."""
    return ctam_call(url, "admin/reset", {})


def wait_for_health(url: str, retries: int = 80, delay: float = 0.25,
                    process: subprocess.Popen | None = None) -> bool:
    """Poll url/health until it answers ok, or until process (if given) dies.

    Pass `process` whenever the caller spawned the server: a healthy /health
    only proves *someone* is listening on that port, and a server that died on
    startup would otherwise look like a successful start, with every node
    silently wired to whatever holds the port.
    """
    health_url = url if url.endswith("/") else f"{url}/"
    health_url += "health"
    for _ in range(retries):
        if process is not None and process.poll() is not None:
            return False
        try:
            with urlopen(Request(health_url, method="GET"), timeout=5) as response:
                body = json.loads(response.read().decode("utf-8"))
                if isinstance(body, dict) and body.get("status") == "ok":
                    return True
        except (HTTPError, URLError, TimeoutError, ValueError):
            pass
        time.sleep(delay)
    return False


class CtamServer:
    """A CTAM server process spawned and owned by the caller.

    state_dir is a plain path (from tempfile.mkdtemp), not a
    TemporaryDirectory object: the latter's GC-triggered cleanup would delete
    the directory out from under the server if a CLI caller exits without
    calling stop() (see --background), since the server is a separate child
    process that outlives its parent.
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
                self.process.wait(timeout=5)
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
                      repo: Path | None = None, ready_retries: int = 240,
                      state_dir: str | Path | None = None, data_dir: bool = True,
                      chain: str = "regtest", epoch_blocks: int | None = None) -> CtamServer:
    """Spawn a CTAM server on host:port; block until healthy.

    With `data_dir`, the server writes its snapshots under `state_dir` and
    loads them back on restart and on POST /admin/reset. Without it, the
    server keeps everything in memory, and a reset forgets every block but
    genesis -- what a test suite that resets between cases needs.

    `chain` is the node's network ("main" or "" for mainnet); the server
    starts from that network's genesis header.

    `epoch_blocks` starts the server with `--epoch epoch_blocks --big-period
    REGTEST_BIG_PERIOD_BLOCKS`, for a regtest node run with
    `-test=epochblocks=<epoch_blocks>`; None keeps the server's 1008 and 144.

    Raises CtamNoGenesis for a network without a genesis header, and
    CtamUnavailable if the repo or seed blob is missing or the server doesn't
    become healthy in time.
    """
    genesis_header(chain)
    repo = check_ctam_available(repo)

    # Refuse to start on an occupied port instead of racing for it: the new
    # server would fail to bind while the squatter kept answering /health, and
    # the node would talk to the squatter. Orphaned servers outliving a killed
    # test run are the usual cause.
    if port_in_use(host, port):
        raise CtamUnavailable(
            f"port {port} on {host} is already in use, most likely by a leftover CTAM server "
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
    command = ctam_command(repo, state_dir, host, port, data_dir, chain, epoch_blocks)

    # Append, not truncate: a state directory outlives the server that made it,
    # and a restart on the same directory keeps the earlier incarnations' logs.
    log_file = open(log_path, "ab")
    log_file.write(f"=== ctam server starting: {' '.join(command)}\n".encode())
    log_file.flush()
    process = subprocess.Popen(command, cwd=str(repo),
                               stdout=log_file, stderr=subprocess.STDOUT)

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

    return CtamServer(process, url, log_path, log_file, state_dir, remove_state_on_stop)


def _main() -> int:
    parser = argparse.ArgumentParser(description="Start a CTAM server for manual/local use.")
    parser.add_argument("--host", default=DEFAULT_HOST)
    parser.add_argument("--port", type=int, default=DEFAULT_PORT)
    parser.add_argument("--repo-root", help="Path to the sibling ctam repo (default: CTAM_REPO_ROOT env or sibling autodetect)")
    parser.add_argument("--chain", default="regtest",
                        help=f"The network whose genesis the server starts from: {', '.join(sorted(GENESIS_HEADERS))}.")
    parser.add_argument("--all-chains", action="store_true",
                        help="With --background: start one server per chain type on the unit suite's ports "
                             f"({', '.join(f'{c} {p}' for c, p in UNIT_TEST_PORTS.items())}) and print one "
                             "line per server. --port and --chain are ignored.")
    parser.add_argument("--state-dir",
                        help="Keep the server's snapshots and log here, and keep them after it stops "
                             "(default: a fresh temporary directory, removed on stop).")
    parser.add_argument("--no-data-dir", action="store_true",
                        help="Keep everything in memory, so POST /admin/reset forgets every block but genesis "
                             "(used by run-all-tests.sh for the C++ unit tests).")
    parser.add_argument("--epoch-blocks", type=int,
                        help="Blocks per epoch, for a regtest node run with -test=epochblocks=<n>; passed as "
                             f"--epoch with --big-period {REGTEST_BIG_PERIOD_BLOCKS} (default: the server's 1008).")
    parser.add_argument("--background", action="store_true",
                        help="Start, wait until healthy, print 'PID=.. URL=.. STATE_DIR=.. LOG=..' and exit "
                             "immediately instead of blocking on Ctrl+C. The server keeps running as a "
                             "detached child process; the caller is responsible for killing PID and "
                             "removing STATE_DIR when done (used by run-all-tests.sh).")
    args = parser.parse_args()

    repo = Path(args.repo_root) if args.repo_root else None
    if args.all_chains:
        if not args.background:
            parser.error("--all-chains needs --background")
        started = []
        try:
            for chain, port in UNIT_TEST_PORTS.items():
                if chain not in GENESIS_HEADERS:
                    # ctest skips the suites on a deferred network; any other
                    # would fail at setup, naming the reason.
                    reason = (f"deferred to {DEFERRED_NETWORKS[chain]}" if chain in DEFERRED_NETWORKS
                              else "its genesis block is not mined for the CTA-SHA256 identity yet")
                    print(f"note: no CTAM server for {chain}: {reason}", file=sys.stderr)
                    continue
                server = start_ctam_server(host=args.host, port=port, repo=repo,
                                           data_dir=not args.no_data_dir, chain=chain)
                started.append(server)
                print(f"CHAIN={chain} PID={server.process.pid} URL={server.url} "
                      f"STATE_DIR={server.state_dir} LOG={server.log_path}", flush=True)
        except (CtamUnavailable, CtamNoGenesis) as exc:
            for server in started:
                server.stop()
            print(f"error: {exc}", file=sys.stderr)
            return 1
        return 0
    try:
        server = start_ctam_server(host=args.host, port=args.port, repo=repo,
                                   state_dir=args.state_dir, data_dir=not args.no_data_dir,
                                   chain=args.chain, epoch_blocks=args.epoch_blocks)
    except (CtamUnavailable, CtamNoGenesis) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    if args.background:
        print(f"PID={server.process.pid} URL={server.url} STATE_DIR={server.state_dir} LOG={server.log_path}")
        return 0

    print(f"CTAM server running at {server.url} (log: {server.log_path})", flush=True)
    print("Press Ctrl+C to stop.", flush=True)

    def _interrupt(_signum, _frame):
        raise KeyboardInterrupt

    signal.signal(signal.SIGTERM, _interrupt)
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
