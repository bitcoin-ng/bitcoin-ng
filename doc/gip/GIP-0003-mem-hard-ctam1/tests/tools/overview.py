#!/usr/bin/env python3
# Copyright (c) 2026-present The BNG developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Turn one test run into a result table and its statistics.

Two inputs, one per suite:

  unit        ctest's JUnit file (`ctest --output-junit FILE`)
  functional  test_runner.py's CSV (`--resultsfile FILE`) and the run's
              tmpdir, from which each failed test's framework log is read

Each test gets a theme (what it exercises), a status, and for a failure an
error class and a one-line signature. The classes are those of
`../error-classes.md`; `classify()` assigns them by matching the signature,
and `../ledger.tsv` fills in by hand what the rules leave UNKNOWN, or, where
a row gives a `match` pattern, overrides any failure whose signature matches.

    overview.py unit --junit unit.xml --out data/RUN-unit.tsv
    overview.py functional --csv f.csv --tmpdir DIR --out data/RUN-functional.tsv
    overview.py stats data/RUN-unit.tsv [--previous data/OLD-unit.tsv]
    overview.py table data/RUN-unit.tsv

`stats` and `table` print Markdown for a report and for the overview pages.
"""

from __future__ import annotations

import argparse
import csv
import re
import sys
import xml.etree.ElementTree as ET
from collections import Counter, defaultdict
from pathlib import Path

HERE = Path(__file__).resolve().parent
LEDGER = HERE.parent / "ledger.tsv"
COLUMNS = ["test", "theme", "status", "seconds", "failed_cases", "class", "signature"]

# --- themes -------------------------------------------------------------------

UNIT_THEMES: list[tuple[str, list[str]]] = [
    ("BNG and CTAM", [r"^bng_", r"^ctam_"]),
    ("Consensus, validation and mining", [
        r"^validation", r"^blockchain_tests$", r"^pow_tests$", r"^versionbits", r"^miner_tests$",
        r"^testnet4_miner", r"^chainstate_write", r"^coins", r"^disconnected_transactions$",
        r"^merkle", r"^pmt_tests$", r"^skiplist", r"^txvalidation", r"^checkqueue",
        r"^blockmanager", r"^blockencodings", r"^sigopcount", r"^transaction_tests$",
        r"^sighash", r"^script", r"^multisig", r"^miniscript", r"^descriptor_tests$",
    ]),
    ("Mempool, policy and fees", [
        r"^mempool", r"^policy", r"^rbf", r"^txpackage", r"^orphanage", r"^cluster_linearize",
        r"^txgraph", r"^miniminer", r"^feefrac", r"^txdownload", r"^txrequest", r"^txreconciliation",
        r"^cuckoocache",
    ]),
    ("P2P and networking", [
        r"^net", r"^addrman", r"^banman", r"^denialofservice", r"^peerman", r"^i2p", r"^pcp",
        r"^torcontrol", r"^sock", r"^bip324", r"^timeoffsets", r"^httpserver", r"^bloom",
        r"^minisketch",
    ]),
    ("Wallet", [
        r"^wallet", r"^coinselect", r"^feebumper", r"^group_outputs", r"^init_tests$", r"^ismine",
        r"^psbt_wallet", r"^scriptpubkeyman", r"^spend_tests$", r"^db_tests$", r"^walletdb",
        r"^walletload",
    ]),
    ("Indexes, storage and node", [
        r"index", r"^dbwrapper", r"^flatfile", r"^node_", r"^interfaces", r"^rest_tests$",
        r"^rpc_tests$", r"^caches", r"^validationinterface", r"^ipc",
    ]),
    ("Crypto, encoding and keys", [
        r"^crypto", r"^hash", r"^key", r"^bip32", r"^base", r"^bech32", r"^arith_uint256",
        r"^uint256", r"^secp256k1", r"^random", r"^compress", r"^serialize", r"^streams",
        r"^serfloat", r"^bswap", r"^amount",
    ]),
    ("Utilities and third-party", [r".*"]),
]

FUNCTIONAL_THEMES = {
    "ctam": "BNG and CTAM",
    "feature": "Node features and consensus",
    "mining": "Mining",
    "p2p": "P2P",
    "rpc": "RPC",
    "interface": "Interfaces (REST, ZMQ, IPC, CLI)",
    "mempool": "Mempool and policy",
    "wallet": "Wallet",
    "tool": "Tools",
    "example": "Example",
}


def unit_theme(name: str) -> str:
    for theme, patterns in UNIT_THEMES:
        if any(re.search(p, name) for p in patterns):
            return theme
    return "Utilities and third-party"


def functional_theme(name: str) -> str:
    return FUNCTIONAL_THEMES.get(name.split("_", 1)[0], "Other")


# --- classes ------------------------------------------------------------------

# First match wins; the order puts the most specific signatures first.
RULES: list[tuple[str, str]] = [
    ("API", r"CTAM /\S+ did not return|unknown field|ctam_version"),
    ("ARCHIVE", r"ctam_trunk_identity|ctam_status|trunk_hash|keep_branch|/branches|state_in_sync|"
                r"POST /mining|cta_sha256\b"),
    ("SERVER", r"Connection refused|RemoteDisconnected|CTAM server (exited|died)|ctam_server\.log"),
    ("TIMEOUT", r"[Tt]imeout|timed out|Timed out"),
    ("FIXTURE", r"hashMerkleRoot|hashGenesisBlock|bad-genesis|assumeutxo|UTXOSnapshot|checkblock\.cpp|"
                r"<hash> != <hash>|unexpected block hash"),
    ("CLIENT", r"parent-not-connected|ctam-state-mismatch|lineage"),
    ("PARAMS", r"RETARGET_INTERVAL|nPowTargetTimespan|DifficultyAdjustmentInterval|cache.*199"),
    ("CONSENSUS", r"bad-ctam|bad-diffbits|high-hash|chainwork|bad-major"),
    ("INFRA", r"no CTAM genesis header|CTAM genesis check failed|No CTAM server at|"
              r"ModuleNotFoundError|ImportError|No such file|Address already in use|"
              r"FileNotFoundError|bootstrap"),
]


def classify(signature: str) -> str:
    for cls, pattern in RULES:
        if re.search(pattern, signature):
            return cls
    return "UNKNOWN"


def normalize(line: str) -> str:
    line = re.sub(r"\x1b\[[0-9;]*m|\[NON-XML-CHAR-0x1B\]\[[0-9;]*m", "", line)
    line = re.sub(r"[0-9a-f]{64}", "<hash>", line)
    line = re.sub(r"/(Users|var|private|tmp)/\S+/", "", line)
    line = re.sub(r"\s+", " ", line).strip()
    return line[:200]


def load_ledger() -> dict[str, dict[str, str]]:
    if not LEDGER.exists():
        return {}
    with LEDGER.open(encoding="utf8") as f:
        rows = csv.DictReader((l for l in f if not l.startswith("#")), delimiter="\t")
        return {r["test"]: r for r in rows if r.get("test")}


def apply_ledger(row: dict) -> dict:
    entry = load_ledger().get(row["test"])
    if not entry or row["status"] == "pass" or not entry.get("class"):
        return row
    pattern = (entry.get("match") or "").strip()
    if (pattern and re.search(pattern, row["signature"])) or (not pattern and row["class"] == "UNKNOWN"):
        row["class"] = entry["class"]
    return row


# --- readers ------------------------------------------------------------------

def read_unit(junit: Path) -> list[dict]:
    rows = []
    for case in ET.parse(junit).getroot().iter("testcase"):
        name = case.get("name", "")
        out = (case.findtext("system-out") or "")
        status = {"run": "pass", "fail": "fail", "notrun": "skip", "disabled": "skip"}.get(
            case.get("status", ""), case.get("status", ""))
        if status == "fail" and re.search(r"Timeout|timed out", out[-2000:]):
            status = "timeout"
        errors = [normalize(re.sub(r'.*error: in "[^"]*": ', "", l))
                  for l in out.splitlines() if re.search(r"error: in \"|fatal error", l)]
        signature = Counter(errors).most_common(1)[0][0] if errors else ""
        if status != "pass" and not signature:
            tail = [l for l in out.splitlines() if l.strip()][-1:]
            signature = normalize(tail[0]) if tail else "no output"
        context = " ".join(l for l in out.splitlines() if re.search(r"\b(Error|Exception):|\[error\]", l))
        rows.append(apply_ledger({
            "test": name, "theme": unit_theme(name), "status": status,
            "seconds": f"{float(case.get('time', 0)):.1f}", "failed_cases": str(len(errors)),
            "class": classify(signature + " " + context) if status != "pass" else "",
            "signature": signature,
        }))
    return rows


def failure_signature(log: Path) -> str:
    if not log.exists():
        return "no test_framework.log"
    lines = log.read_text(encoding="utf8", errors="replace").splitlines()
    # The framework logs "TestFramework (ERROR): ..." and then the traceback;
    # the line that says what failed is the exception at the traceback's end.
    exception = re.compile(r"^[\w.]*(Error|Exception|Exit|Interrupt)\b.*")
    found = [l.strip() for l in lines if exception.match(l.strip())]
    if found:
        return normalize(found[0])
    errors = [l for l in lines if "(ERROR)" in l and not l.rstrip().endswith(":")]
    if errors:
        return normalize(errors[0].split("(ERROR): ", 1)[-1])
    tail = [l for l in lines if l.strip()][-1:]
    return normalize(tail[0]) if tail else "empty log"


def read_functional(results: Path, tmpdir: Path | None) -> list[dict]:
    rows = []
    with results.open(encoding="utf8") as f:
        for r in csv.DictReader(f):
            name = r["test"]
            status = {"Passed": "pass", "Failed": "fail", "Skipped": "skip"}.get(r["status"], r["status"].lower())
            signature = ""
            if status == "fail" and tmpdir:
                stem = name.split(" ")[0].removesuffix(".py")
                logs = sorted(tmpdir.glob(f"{stem}*/test_framework.log"))
                signature = failure_signature(logs[0]) if logs else "no log kept"
            rows.append(apply_ledger({
                "test": name, "theme": functional_theme(name), "status": status,
                "seconds": r.get("duration", r.get("time", "")), "failed_cases": "",
                "class": classify(signature) if status == "fail" else "",
                "signature": signature,
            }))
    return rows


# --- output -------------------------------------------------------------------

def write_tsv(rows: list[dict], out: Path) -> None:
    out.parent.mkdir(parents=True, exist_ok=True)
    with out.open("w", encoding="utf8", newline="") as f:
        w = csv.DictWriter(f, COLUMNS, delimiter="\t")
        w.writeheader()
        w.writerows(rows)


def read_tsv(path: Path) -> list[dict]:
    with path.open(encoding="utf8") as f:
        return list(csv.DictReader(f, delimiter="\t"))


def stats(rows: list[dict], previous: list[dict] | None) -> str:
    out = []
    total = Counter(r["status"] for r in rows)
    n = len(rows)
    out.append("| Status | Tests | Share |\n| --- | ---: | ---: |")
    for s in ("pass", "fail", "timeout", "skip"):
        if total[s]:
            out.append(f"| {s} | {total[s]} | {100 * total[s] / n:.0f}% |")
    out.append(f"| total | {n} | |\n")

    themes = defaultdict(Counter)
    for r in rows:
        themes[r["theme"]][r["status"]] += 1
    out.append("| Theme | Tests | Pass | Fail | Skip |\n| --- | ---: | ---: | ---: | ---: |")
    for t, c in sorted(themes.items(), key=lambda kv: -sum(kv[1].values())):
        out.append(f"| {t} | {sum(c.values())} | {c['pass']} | {c['fail'] + c['timeout']} | {c['skip']} |")
    out.append("")

    classes = Counter(r["class"] for r in rows if r["status"] in ("fail", "timeout"))
    if classes:
        out.append("| Error class | Tests |\n| --- | ---: |")
        for c, k in classes.most_common():
            out.append(f"| {c} | {k} |")
        out.append("")

    if previous is not None:
        before = {r["test"]: r["status"] for r in previous}
        fixed = [r["test"] for r in rows if r["status"] == "pass" and before.get(r["test"], "pass") != "pass"]
        broke = [r["test"] for r in rows if r["status"] in ("fail", "timeout") and before.get(r["test"]) == "pass"]
        skipped = [r["test"] for r in rows if r["status"] == "skip" and before.get(r["test"], "skip") != "skip"]
        out.append(f"Against the previous run: {len(fixed)} now pass, {len(broke)} now fail, "
                   f"{len(skipped)} now skipped.\n")
        for label, names in (("Now pass", fixed), ("Now fail", broke), ("Now skipped", skipped)):
            if names:
                out.append(f"{label}: " + ", ".join(f"`{x}`" for x in names) + "\n")
    return "\n".join(out)


def table(rows: list[dict]) -> str:
    out = []
    by_theme = defaultdict(list)
    for r in rows:
        by_theme[r["theme"]].append(r)
    for theme in sorted(by_theme):
        out.append(f"### {theme}\n")
        out.append("| Test | Status | Seconds | Class | Signature |\n| --- | --- | ---: | --- | --- |")
        for r in sorted(by_theme[theme], key=lambda r: r["test"]):
            sig = r["signature"].replace("|", "\\|")
            if r["failed_cases"] not in ("", "0"):
                sig = f"{r['failed_cases']} cases: {sig}"
            out.append(f"| `{r['test']}` | {r['status']} | {r['seconds']} | {r['class']} | {sig} |")
        out.append("")
    return "\n".join(out)


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    u = sub.add_parser("unit"); u.add_argument("--junit", type=Path, required=True); u.add_argument("--out", type=Path, required=True)
    f = sub.add_parser("functional"); f.add_argument("--csv", type=Path, required=True)
    f.add_argument("--tmpdir", type=Path); f.add_argument("--out", type=Path, required=True)
    s = sub.add_parser("stats"); s.add_argument("tsv", type=Path); s.add_argument("--previous", type=Path)
    t = sub.add_parser("table"); t.add_argument("tsv", type=Path)
    a = p.parse_args()
    if a.cmd == "unit":
        write_tsv(read_unit(a.junit), a.out)
    elif a.cmd == "functional":
        write_tsv(read_functional(a.csv, a.tmpdir), a.out)
    elif a.cmd == "stats":
        print(stats(read_tsv(a.tsv), read_tsv(a.previous) if a.previous else None))
    else:
        print(table(read_tsv(a.tsv)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
