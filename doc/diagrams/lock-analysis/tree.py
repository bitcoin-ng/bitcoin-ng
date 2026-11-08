#!/usr/bin/env python3
"""Build a cs_main call tree: who opens a lock scope, and what runs inside it."""
import os, re, sys
from collections import defaultdict

ROOT = "/Users/yy/code/bitcoin-ng/bng/bng-feature-GIP-0003-2d-diff/src"
SKIP = ("leveldb","secp256k1","crc32c","minisketch","univalue","bench","test")

ACQ  = re.compile(r'\b(?:LOCK2?|WITH_LOCK)\s*\(\s*(?:::)?cs_main\b')
ACQ2 = re.compile(r'\bLOCK2\s*\([^),]*,\s*(?:::)?cs_main\b')
REQ  = re.compile(r'\b(?:EXCLUSIVE_LOCKS_REQUIRED|SHARED_LOCKS_REQUIRED)\s*\([^)]*(?:::)?cs_main\b')
HELD = re.compile(r'\bAssertLockHeld\s*\(\s*(?:::)?cs_main\b')
EXCL = re.compile(r'\bLOCKS_EXCLUDED\s*\([^)]*(?:::)?cs_main\b')
NOTH = re.compile(r'\bAssertLockNotHeld\s*\(\s*(?:::)?cs_main\b')

DEFN = re.compile(
    r'^(?:template\s*<[^>]*>\s*)?'
    r'(?:static\s+|inline\s+|virtual\s+|constexpr\s+|explicit\s+)*'
    r'(?:[\w:<>,~&*\s\[\]]+?\s[\*&]?\s*)?'
    r'((?:[\w~]+::)*[\w~]+)\s*\(')
CALL = re.compile(r'\b([A-Za-z_]\w*)\s*\(')
BAD = {"EXCLUSIVE_LOCKS_REQUIRED","SHARED_LOCKS_REQUIRED","LOCKS_EXCLUDED",
       "GUARDED_BY","PT_GUARDED_BY","ACQUIRED_BEFORE","ACQUIRED_AFTER","NO_THREAD_SAFETY_ANALYSIS",
       "if","for","while","switch","return","catch","else","do","sizeof","assert",
       "static_assert","namespace","LOCK","LOCK2","WITH_LOCK","AssertLockHeld",
       "AssertLockNotHeld","Assert","CHECK_NONFATAL","LogPrintf","LogDebug",
       "LogWarning","LogError","strprintf","std","new","delete","throw","printf"}

files=[]
for dp,dn,fns in os.walk(ROOT):
    dn[:]=[d for d in dn if d not in SKIP]
    for f in fns:
        if f.endswith((".cpp",".h")): files.append(os.path.join(dp,f))

bodies={}        # qualified fn name -> (relpath, startline, [body lines])
requires=set()   # fn names annotated/asserting cs_main-required
excluded=set()
acquires={}      # fn name -> [line numbers where it opens a scope]

for p in files:
    rel=os.path.relpath(p,ROOT)
    try: lines=open(p,encoding="utf-8",errors="replace").readlines()
    except OSError: continue
    depth=0; cur=None; start=0; buf=[]; fndepth=None
    for i,raw in enumerate(lines,1):
        s=raw.rstrip("\n")
        # a definition may sit inside `namespace { ... }`, so key on "not
        # currently inside a function body" rather than on brace depth 0.
        if cur is None and s and not s[0].isspace() and not s.startswith(("#","//","*","/*")):
            m=DEFN.match(s)
            if m and m.group(1) not in BAD and not s.rstrip().endswith(";"):
                cur=m.group(1); start=i; buf=[]; fndepth=depth
        if cur: buf.append((i,s))
        # declaration-site annotations (headers) attach to the name on the line
        if REQ.search(s) or HELD.search(s):
            m=DEFN.match(s.lstrip()) or DEFN.match(s)
            nm=m.group(1) if m and m.group(1) not in BAD else cur
            if nm: requires.add(nm.split("::")[-1])
        if EXCL.search(s) or NOTH.search(s):
            m=DEFN.match(s.lstrip()) or DEFN.match(s)
            nm=m.group(1) if m and m.group(1) not in BAD else cur
            if nm: excluded.add(nm.split("::")[-1])
        if (ACQ.search(s) or ACQ2.search(s)) and cur:
            acquires.setdefault(cur,[]).append((rel,i))
        depth+=s.count("{")-s.count("}")
        if depth<0: depth=0
        if cur is not None and fndepth is not None and depth<=fndepth and "}" in s and i>start:
            bodies.setdefault(cur,(rel,start,buf)); cur=None; buf=[]; fndepth=None
    if cur and buf: bodies.setdefault(cur,(rel,start,buf))

def callees(fn):
    if fn not in bodies: return []
    out=[]
    for i,s in bodies[fn][2]:
        if s.lstrip().startswith(("//","*","/*")): continue
        for c in CALL.findall(s):
            if c in BAD or c==fn.split("::")[-1]: continue
            out.append((c,i))
    return out

from collections import Counter as _C
_dupes=_C(k.split("::")[-1] for k in bodies)
short={k.split("::")[-1]:k for k in bodies}
AMBIG={n for n,c in _dupes.items() if c>1}
GENERIC={"GetConsensus","ToString","GetHash","size","empty","begin","end","get","c_str"}
BLOCKING=re.compile(r'\b(VerifyHeader|CheckCtamProofOfWork|Status|PostCtaSha256Message|'
                    r'CreateBranch|RewindBranch|DeleteBranch|GetBranch|CommitBranch|'
                    r'ReplayAndCommitRun|EnsureContextSize|RequestJSON)\b')

def walk(fn,depth,seen,maxd,out):
    if depth>maxd: return
    emitted=set()
    for c,ln in callees(fn):
        if c in emitted or c in seen: continue
        import os as _os
        if not _os.environ.get("FOLLOW_ALL"):
            if c not in requires or c in GENERIC: continue
        else:
            if c in GENERIC or short.get(c) not in bodies: continue
        emitted.add(c)
        full=short.get(c,c)
        loc=f"{bodies[full][0]}:{bodies[full][1]}" if full in bodies else "decl-only"
        flag=" *** BLOCKING REST ***" if BLOCKING.search(c) else ""
        flag+="  [requires cs_main]" if c in requires else ""
        flag+="  [LOCKS_EXCLUDED cs_main !!]" if c in excluded else ""
        amb=" (ambiguous name)" if c in AMBIG else ""
        out.append(("  "*depth + f"|- {c}(){amb}  {loc}{flag}", c, depth))
        walk(full,depth+1,seen|{c},maxd,out)

roots=sys.argv[1:] or []
if not roots:
    print(f"acquire sites: {sum(len(v) for v in acquires.values())} in {len(acquires)} functions")
    print(f"functions requiring cs_main: {len(requires)}")
    print(f"functions excluding cs_main: {len(excluded)}\n")
    print("=== Top lock-scope openers (functions with the most LOCK(cs_main) sites) ===")
    for fn,sites in sorted(acquires.items(),key=lambda kv:-len(kv[1]))[:25]:
        print(f"{len(sites):>3}x  {fn:<48} {sites[0][0]}")
else:
    for r in roots:
        full=short.get(r,r)
        if full not in bodies:
            print(f"?? {r} not found"); continue
        rel,ln,_=bodies[full]
        opens=acquires.get(full,[])
        tag=f"OPENS cs_main @ {','.join(str(l) for _,l in opens)}" if opens else \
            ("requires cs_main" if r in requires else "no direct cs_main")
        print(f"\n{r}()  {rel}:{ln}   [{tag}]")
        out=[]; walk(full,1,{r},4,out)
        for line,_,_ in out: print(line)
