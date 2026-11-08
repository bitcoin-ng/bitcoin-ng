#!/usr/bin/env python3
"""Classify and attribute every cs_main mention in the BNG tree."""
import os, re, sys, json
from collections import defaultdict, Counter

ROOT = "/Users/yy/code/bitcoin-ng/bng/bng-feature-GIP-0003-2d-diff/src"
SKIP_DIRS = ("leveldb", "secp256k1", "crc32c", "minisketch", "univalue", "bench")

# classification order matters: first match wins
KINDS = [
    ("ACQUIRE",      re.compile(r'\bLOCK2?\s*\(\s*(?:::)?cs_main\b')),
    ("ACQUIRE",      re.compile(r'\bLOCK2\s*\([^)]*,\s*(?:::)?cs_main\b')),
    ("ACQUIRE-EXPR", re.compile(r'\bWITH_LOCK\s*\(\s*(?:::)?cs_main\b')),
    ("TRY/REVERSE",  re.compile(r'\b(TRY_LOCK|REVERSE_LOCK|UNIQUE_LOCK)\s*\(\s*(?:::)?cs_main\b')),
    ("REQUIRES",     re.compile(r'\bEXCLUSIVE_LOCKS_REQUIRED\s*\([^)]*(?:::)?cs_main\b')),
    ("SHARED-REQ",   re.compile(r'\bSHARED_LOCKS_REQUIRED\s*\([^)]*(?:::)?cs_main\b')),
    ("EXCLUDES",     re.compile(r'\bLOCKS_EXCLUDED\s*\([^)]*(?:::)?cs_main\b')),
    ("ASSERT-HELD",  re.compile(r'\bAssertLockHeld\s*\(\s*(?:::)?cs_main\b')),
    ("ASSERT-FREE",  re.compile(r'\bAssertLockNotHeld\s*\(\s*(?:::)?cs_main\b')),
    ("GUARDS-DATA",  re.compile(r'\bGUARDED_BY\s*\(\s*(?:::)?cs_main\b')),
    ("DECL",         re.compile(r'\b(extern\s+RecursiveMutex|RecursiveMutex)\s+cs_main\b')),
]
COMMENT = re.compile(r'^\s*(//|\*|/\*)')

# Heuristic C++ definition detector: a line starting at column 0 (or after
# 'static'/'inline'/etc.) that contains '(' and is not a macro/comment.
FUNCDEF = re.compile(
    r'^(?:template\s*<[^>]*>\s*)?'
    r'(?:static\s+|inline\s+|virtual\s+|constexpr\s+|explicit\s+|friend\s+)*'
    r'(?:[\w:<>,~&*\s\[\]]+?\s[\*&]?\s*)?'          # return type (optional)
    r'((?:[\w~]+::)*[\w~]+)\s*\('                    # qualified name
)
BAD_NAMES = {"if","for","while","switch","return","catch","else","do","sizeof",
             "static_assert","assert","BOOST_AUTO_TEST_CASE","namespace"}

def enclosing_functions(path, lines):
    """Map line-number -> best-guess enclosing function name."""
    owner = {}
    cur = None
    depth = 0
    for i, ln in enumerate(lines, 1):
        stripped = ln.rstrip("\n")
        # track brace depth crudely (ignores strings/comments; good enough)
        if depth == 0 and stripped and not stripped[0].isspace() \
           and not COMMENT.match(stripped) and not stripped.startswith("#"):
            m = FUNCDEF.match(stripped)
            if m and m.group(1) not in BAD_NAMES:
                cur = m.group(1)
        owner[i] = cur
        depth += stripped.count("{") - stripped.count("}")
        if depth < 0:
            depth = 0
        if depth == 0 and stripped.endswith("}"):
            pass
    return owner

def classify(line):
    for kind, rx in KINDS:
        if rx.search(line):
            return kind
    if COMMENT.match(line):
        return "COMMENT"
    return "OTHER"

rows = []
for dirpath, dirnames, filenames in os.walk(ROOT):
    dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS and d != "test"]
    if "/test" in dirpath:
        continue
    for fn in filenames:
        if not fn.endswith((".cpp", ".h")):
            continue
        p = os.path.join(dirpath, fn)
        rel = os.path.relpath(p, ROOT)
        try:
            lines = open(p, encoding="utf-8", errors="replace").readlines()
        except OSError:
            continue
        if not any("cs_main" in l for l in lines):
            continue
        owner = enclosing_functions(p, lines)
        for i, l in enumerate(lines, 1):
            if "cs_main" not in l:
                continue
            rows.append({
                "file": rel, "line": i, "kind": classify(l),
                "fn": owner.get(i) or "<file scope>",
                "text": l.strip()[:150],
            })

json.dump(rows, open(sys.argv[1], "w"), indent=1)

# ---- report: per-file matrix -------------------------------------------
order = ["ACQUIRE","ACQUIRE-EXPR","TRY/REVERSE","REQUIRES","SHARED-REQ",
         "ASSERT-HELD","EXCLUDES","ASSERT-FREE","GUARDS-DATA","DECL",
         "COMMENT","OTHER"]
per = defaultdict(Counter)
for r in rows:
    per[r["file"]][r["kind"]] += 1

hdr = ["ACQ","W_LK","TRY","REQ","SHR","ASRT","EXCL","NOTH","GUARD","DECL","CMT","OTH"]
print(f"{'file':<34}" + "".join(f"{h:>6}" for h in hdr) + f"{'TOT':>7}")
print("-" * (34 + 6*len(hdr) + 7))
tot = Counter()
for f, c in sorted(per.items(), key=lambda kv: -sum(kv[1].values())):
    n = sum(c.values())
    tot.update(c)
    print(f"{f:<34}" + "".join(f"{c[k] or '':>6}" for k in order) + f"{n:>7}")
print("-" * (34 + 6*len(hdr) + 7))
print(f"{'TOTAL':<34}" + "".join(f"{tot[k] or '':>6}" for k in order)
      + f"{sum(tot.values()):>7}")
