# Project knowledge base

Treat `doc/` as a modular knowledge base:

- `doc/stack.md` declares the languages, tooling, and code conventions. Follow it
  when writing code or adding a dependency.
- `doc/gip/` holds the numbered Generation Improvement Proposals: BNG's ADRs,
  and the only place a decision is recorded.
- `doc/issues/` is the Kanban board of open work, one issue per topic, indexed
  by `doc/issues/kanban.yaml`. It is the only place open work is tracked: no
  work-item tables, `STATUS.md` files or to-do lists elsewhere.
- `doc/memory/` holds small real-time decisions. It is local to a checkout and
  not checked in.
- `doc/wiki/` contains hyper-markdown (`.hmd`) cards.
- `doc/status/` audits the knowledge base itself: `.hmd` pages rendered with
  `hql render` from the issues and the GIPs, and `inconsistencies.md` records
  `INC-NN` findings.
- `doc/legacy/` is Bitcoin Core's documentation, unchanged from v30.0.
- `.grem/` contains dormant grem control data and copyable prompts.

At the start of every agent invocation, read every file under `doc/memory/` and
include that context in the work.

Ignore `.grem/**` during ordinary work. Do not inspect, summarize, follow, or
modify its contents unless the user explicitly asks to execute a grem workflow
or supplies a grem prompt for execution.

# Tests 

Run tests with `./run-all-tests.sh`. 

First argument can be one of the following:

  all                      Run cpp-unit-tests then functional-python-tests
  cpp-unit-tests           Build and run the C++ ctest suite only
  functional-python-tests  Run the Python functional test suite only

Or even 

  ./run-all-tests.sh <testname>

# Comments and docstrings: current design only

**Comments describe the code as it is now.** No version archaeology, no "previously", no
"an earlier draft claimed", no "this used to be X". Delete history when you find it in a
comment you are editing; do not extend it.

This project carries a large body of specs, GIP documents and archive material, and that is
where causality and history belong. Duplicating it into comments makes the code confusing and
inconsistent, because the two drift apart. BNG has no network and no deployed versions, so a
historical framing buys a reader nothing.

Rules:
- Write what the code does and why it is this way, in as few lines as it takes. A docstring is
  not an essay.
- If the causality genuinely matters, put it in the spec and link to the spec from one line.
- Version numbers are fine when **operational** — an error message naming the minimum CTAM
  release an operator must upgrade to. They are not fine when they narrate what an older
  release did.
- The same applies to test files. A test's docstring says what it establishes, not what an
  earlier version of the test got wrong.

# Copyright Headers (BNG)

Every source file **added or modified** in this repo must carry a BNG copyright line, in
addition to (never replacing) any upstream Bitcoin Core / Satoshi copyright lines.

The BNG line is:

```
// Copyright (c) <year>-present The BNG developers
```

where `<year>` is the year the file was first authored or modified by BNG (use the current
year, e.g. `2026`).

Rules:
- **Modifying an existing Core file**: keep all existing `// Copyright ...` lines and insert
  the BNG line immediately after the last of them (before the `// Distributed under ...` line).
- **Adding a new BNG file**: start with the BNG line, then the standard MIT
  `// Distributed under ... file COPYING ...` two-line notice. If the new file is derived from
  an upstream Core file, keep the original Core copyright line above the BNG line too.
- Never write `BNG Developers` or `The Bitcoin-NG developers`; the canonical form is
  **`The BNG developers`** (matching the `COPYING` file and `src/clientversion.cpp`).
- Do **not** touch vendored subtrees (`src/leveldb`, `src/secp256k1`, `src/crc32c`,
  `src/minisketch`, `src/univalue`).

Example (modified Core file):

```
// Copyright (c) 2009-present The Bitcoin Core developers
// Copyright (c) 2026-present The BNG developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
```

# Naming the two processes

A BNG deployment runs **two long-lived processes**, and both of them are daemons in the
ordinary Unix sense. "Daemon" therefore names a *property both share*, not one of them.

| Process | Call it | Never call it |
|---|---|---|
| `bitcoind` | **the node**, or `bitcoind` | "the daemon" (even though it is one; `bitcoind`'s own `d` stands for daemon) |
| `ctam` | **the CTAM server** (REST API server for mining and verification) | "the daemon", "the CTAM daemon" |

Rules:
- Never use bare **"the daemon"** to mean either process. In prose that mentions both, it is
  ambiguous by construction; in prose that mentions one, it is ambiguous to the next reader.
- Write **"the CTAM server"** in full on first use in a docstring/comment block, and keep
  saying "the CTAM server" — do not shorten to "the server" once "the node" is also in play,
  since both are servers (RPC and REST respectively).
- When you genuinely mean *the process*, say "the CTAM server process" or "the `ctam`
  process" — not "the daemon process".
- Symbol names already follow this: `start_ctam_server_for()`, `stop_ctam_server()`,
  `restart_ctam_server()`, `ctam_server_bootstrap.py`, `CTAM_SERVER_MODE`. Prose must match
  the symbols it describes.
- The same discipline applies to **"trunk"** — CTAM's committed state, never the node's chain.

# Naming the CTAM overlay: "trunk overlay", never "branch"

CTAM has exactly two things: the **trunk** (committed state) and **trunk overlays** layered on
top of it.

A **trunk overlay** is a scratch buffer. You create one over the trunk, run work on it, and
then decide what happens to it:

- **commit** it — the trunk absorbs the overlay and becomes the new committed state; or
- **discard** it — the trunk never moves and the work leaves no trace.

That decision is the whole point of the thing, and "branch" hides it. In prose, always write
**trunk overlay**.

Rules:
- **"Branch" in prose means the BNG block tree, and nothing else.** Two chains forking at a
  block are branches. A CTAM scratch buffer is not.
- **Keep the literal identifiers.** The CTAM API and Rust types are named `branch` throughout —
  `POST /branches`, `/branches/{key}/rewind`, `BranchState`, `branch_key`, `committed_branch_stack`,
  `CreateBranch()`, `DeleteBranch()`, `keep_branch`. Quote those exactly when naming an
  endpoint, type, or field. This is the one place prose and symbols deliberately diverge: say
  "the trunk overlay created by `POST /branches`", not "the branch".
- **Say what happens to the overlay.** "Verify on a trunk overlay and discard it" carries the
  cost model; "verify on a branch" does not. Name the ending — committed, discarded, retained
  for reuse.
- An overlay is **not** empty just because a caller chose not to run work on it. Hashing a
  header through CTAM touches contexts, and the overlay that comes back holds them. Do not
  describe or propose a commit of an overlay that carries no work — a commit records a state
  transition, not a bookkeeping row.

# GIP-0003 consensus invariants

Facts about this codebase that are easy to get wrong and expensive to re-derive. Verify against
the code before relying on them, but do not re-argue them from first principles.

## One proof-of-work, two cost dimensions

There is **no algorithm switching**. Every BNG block is proved by CTA-SHA256 (`csha256`) via
CTAM, always. GIP-0003 is about which of two *cost dials* retargets each week: `nBits` (energy)
or `nMajorWorkCtxSize` (memory). Anything describing "lanes", `nMemBits`, or a SHA256d/CTAM
switch is stale — including `doc/gip/accepted/GIP-0003-dual-mining-difficulty/README.md`,
which is retained for provenance only. The current model is in that directory's
`energy-vs-mem.md`.

## The work requirement is branch-period-constant

Without the min-difficulty exception,
`WorkRequirements{nBits, nMajorWorkCtxSize, nMinorWorkRounds}` changes **only at a retarget
boundary**. On `fPowAllowMinDifficultyBlocks` networks, `nBits` can also change per block during
an ENERGY week. `nMinorWorkRounds` is a consensus constant that never moves.

The value established at a boundary depends on that branch's previous tuple, retarget-window
timestamps, and parent median-time-past. It is therefore **not globally determined by height**.
It is reusable from `ActiveChain().Tip()` only when the candidate batch is strictly inside the
tip's period and its known first parent shares the tip's period-boundary ancestor. The current
prefilter also declines all `fPowAllowMinDifficultyBlocks` networks because energy difficulty
can be candidate-time-dependent.

**Do not claim the tuple always needs the candidate's immediate parent.** Descendants sharing a
known period boundary reuse one tuple. But do not claim the active tip is authoritative merely
because the heights share a numbered period either. See `unified-pow-check.md` §6.1. For headers
connecting to nothing we hold, height and boundary ancestry are unknown and CTAM returns *cannot tell*
(`BRANCH_STATE_MISMATCH`), not *invalid*, and `Misbehaving()` on a cannot-tell would let an
attacker get honest peers banned.

## B_0 is the seed blob, never zeros

The state genesis is hashed against, B_0, is the 2^27-bit seed blob (`minrndseed.blob`, SHA-256 in
`ctam_resize_seed_blob_sha256`) on every network, regtest and tests included. This is production
behaviour: the CTAM server's initial state in memory is random, not structured, and a zero-filled
one is not a mode BNG runs in. Every network pins `ctam_init_b0_with_random_blob_seed = true`, which
puts `0x01` into the network identity S0 (`d0b3eb32…` for the shipped blob).

## Claims about cost must be measured

Do not assert that a verification path is too expensive without benchmarking it. The
"2000 daemon round-trips per HEADERS message is prohibitive" objection was asserted and never
measured; it should not be repeated as established.

<!-- rtk-instructions v2 -->
# RTK (Rust Token Killer) - Token-Optimized Commands

## Golden Rule

**Always prefix commands with `rtk`**. If RTK has a dedicated filter, it uses it. If not, it passes through unchanged. This means RTK is always safe to use.

**Important**: Even in command chains with `&&`, use `rtk`:
```bash
# ❌ Wrong
git add . && git commit -m "msg" && git push

# ✅ Correct
rtk git add . && rtk git commit -m "msg" && rtk git push
```

## RTK Commands by Workflow

### Build & Compile (80-90% savings)
```bash
rtk cargo build         # Cargo build output
rtk cargo check         # Cargo check output
rtk cargo clippy        # Clippy warnings grouped by file (80%)
rtk tsc                 # TypeScript errors grouped by file/code (83%)
rtk lint                # ESLint/Biome violations grouped (84%)
rtk prettier --check    # Files needing format only (70%)
rtk next build          # Next.js build with route metrics (87%)
```

### Test (60-99% savings)
```bash
rtk cargo test          # Cargo test failures only (90%)
rtk go test             # Go test failures only (90%)
rtk jest                # Jest failures only (99.5%)
rtk vitest              # Vitest failures only (99.5%)
rtk playwright test     # Playwright failures only (94%)
rtk pytest              # Python test failures only (90%)
rtk rake test           # Ruby test failures only (90%)
rtk rspec               # RSpec test failures only (60%)
rtk test <cmd>          # Generic test wrapper - failures only
```

### Git (59-80% savings)
```bash
rtk git status          # Compact status
rtk git log             # Compact log (works with all git flags)
rtk git diff            # Compact diff (80%)
rtk git show            # Compact show (80%)
rtk git add             # Ultra-compact confirmations (59%)
rtk git commit          # Ultra-compact confirmations (59%)
rtk git push            # Ultra-compact confirmations
rtk git pull            # Ultra-compact confirmations
rtk git branch          # Compact branch list
rtk git fetch           # Compact fetch
rtk git stash           # Compact stash
rtk git worktree        # Compact worktree
```

Note: Git passthrough works for ALL subcommands, even those not explicitly listed.

### GitHub (26-87% savings)
```bash
rtk gh pr view <num>    # Compact PR view (87%)
rtk gh pr checks        # Compact PR checks (79%)
rtk gh run list         # Compact workflow runs (82%)
rtk gh issue list       # Compact issue list (80%)
rtk gh api              # Compact API responses (26%)
```

### JavaScript/TypeScript Tooling (70-90% savings)
```bash
rtk pnpm list           # Compact dependency tree (70%)
rtk pnpm outdated       # Compact outdated packages (80%)
rtk pnpm install        # Compact install output (90%)
rtk npm run <script>    # Compact npm script output
rtk npx <cmd>           # Compact npx command output
rtk prisma              # Prisma without ASCII art (88%)
```

### Files & Search (60-75% savings)
```bash
rtk ls <path>           # Tree format, compact (65%)
rtk read <file>         # Code reading with filtering (60%)
rtk grep <pattern>      # Search grouped by file (75%). Format flags (-c, -l, -L, -o, -Z) run raw.
rtk find <pattern>      # Find grouped by directory (70%)
```

### Analysis & Debug (70-90% savings)
```bash
rtk err <cmd>           # Filter errors only from any command
rtk log <file>          # Deduplicated logs with counts
rtk json <file>         # JSON structure without values
rtk deps                # Dependency overview
rtk env                 # Environment variables compact
rtk summary <cmd>       # Smart summary of command output
rtk diff                # Ultra-compact diffs
```

### Infrastructure (85% savings)
```bash
rtk docker ps           # Compact container list
rtk docker images       # Compact image list
rtk docker logs <c>     # Deduplicated logs
rtk kubectl get         # Compact resource list
rtk kubectl logs        # Deduplicated pod logs
```

### Network (65-70% savings)
```bash
rtk curl <url>          # Compact HTTP responses (70%)
rtk wget <url>          # Compact download output (65%)
```

### Meta Commands
```bash
rtk gain                # View token savings statistics
rtk gain --history      # View command history with savings
rtk discover            # Analyze Claude Code sessions for missed RTK usage
rtk proxy <cmd>         # Run command without filtering (for debugging)
rtk init                # Add RTK instructions to CLAUDE.md
rtk init --global       # Add RTK to ~/.claude/CLAUDE.md
```

## Token Savings Overview

| Category | Commands | Typical Savings |
|----------|----------|-----------------|
| Tests | vitest, playwright, cargo test | 90-99% |
| Build | next, tsc, lint, prettier | 70-87% |
| Git | status, log, diff, add, commit | 59-80% |
| GitHub | gh pr, gh run, gh issue | 26-87% |
| Package Managers | pnpm, npm, npx | 70-90% |
| Files | ls, read, grep, find | 60-75% |
| Infrastructure | docker, kubectl | 85% |
| Network | curl, wget | 65-70% |

Overall average: **60-90% token reduction** on common development operations.
<!-- /rtk-instructions -->
