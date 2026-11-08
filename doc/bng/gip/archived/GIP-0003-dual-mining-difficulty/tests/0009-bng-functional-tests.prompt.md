# Prompt — issue 0009

Paste the block below into a new session started in
`/Users/yy/code/bitcoin-ng/ctam`. The agent works on its own, in a loop of
small verified steps, until the issue's "Done when" holds or it reaches a
question only the user can answer.

---

Carry out [issue 0009](0009-bng-functional-tests.md): port BNG's Python
functional suite, and every other BNG test still written against the archive
ctam server, to ctam 1.0. Read `doc/memory/*` first, as `CLAUDE.md` requires,
then the issue, the Test Plan and sections 3 to 8 of
[CTAM-0009](../proposals/CTAM-0009/README.md), and [the API](../api/README.md).

## The two programs

The node is BNG's `bitcoind`, in
`/Users/yy/code/bitcoin-ng/bng/`. The server is ctam 1.0.0, the Rust binary
of this repository (`cargo build --release` gives `target/release/ctam`).
The server has seven routes and never serves state; a block's hash is its
CTA-SHA256 digest; a refusal carries a `code`. Nothing is rewound or
committed: the archive's trunk, branches, checkpoint, rewind depth, pending
resize and mining jobs do not exist.

## Rules

- **Where to work.** Never commit on the user's BNG worktrees. Create a side
  worktree on a new branch, as the issue's last question settles, and commit
  there with `git -c commit.gpgsign=false`. Tell the user the branch name.
- **BNG is not inferred.** Every claim about what BNG does cites the file it
  was read from. Where BNG's code and its documents disagree, the code wins
  and the disagreement is reported. Do not cite text you wrote in the same
  session as evidence.
- **Consensus is untouched.** Change tests, the test framework, test
  scripts and test docs only. If a test can only pass by changing node code,
  stop and report it; do not change `src/` beyond `src/test/`.
- **No state routes.** A test that needs a server's state reads it through
  the routes the API has, or not at all. Do not add a route to ctam for a
  test.
- **Run against the Rust server**, with the bootstrap that knows
  `CTAM_SERVER_BIN`. Drop `build_all_test/test/cache` and any persisted
  `ctam_state` before the first run, as BNG's STATUS item H-03 asks.
- **Words.** Overlay, branch, journal and snapshot have ctam's meanings
  (`doc/memory/bng-vocabulary.md`). Trunk, commit, rewind, fast-forward,
  trunk hash and checkpoint leave BNG's tests with the code that used them.
- **Citations.** Name what is cited. Never use a section sign or a pilcrow.
- No authorship or attribution line in any commit, file or comment.

## Order

1. **Unblock the import.** Remove `ctam_status`, `ctam_trunk_hash` and
   `assert_ctam_initial_state` from `test_framework.py`; rewrite
   `assert_ctam_at_genesis` on `GET /info` and `GET /blocks`. Check that
   `test_runner.py --help` runs.
2. **Port the block solver** to `POST /mine` for solving and a single-nonce
   `POST /mine` for an id, with the nonce at offset 0. Delete the branch,
   rewind and trunk-history code. Run `mining_template_verification.py`,
   `p2p_header_height_claims.py` and `feature_block.py`; a pass here is the
   first evidence the framework works.
3. **Run the whole base suite once** and record every failure before fixing
   any more, so the issue has a baseline.
4. **The ctam tests**, one commit each, in the issue's table order of
   verdicts: rewrites first, then deletions. Each rewritten test states in
   its docstring the property it now pins, in 1.0 terms.
5. **`feature_dual_pow.py`** per phase, as the user answers question 2.
6. **The chain cache** past one 1008-block boundary only if a test needs it;
   measure the cache build time and say so.
7. **C++**: add the two missing cases to `src/test/bng/ctam_miner_tests.cpp`
   (lineage repair at an epoch boundary) and a startup-selection test with
   the four cases of CTAM-0009 section 6. Fix `run-local-ctam.sh` to the 1.0
   flags.
8. **Docs and STATUS**, as the user answers question 3; update T-01, T-09,
   T-10, T-11 and T-13 from what the run showed.

## What to produce

- The commits on the BNG side branch, each with the tests it changed passing.
- In the issue, a `## Findings` section: every test with its final verdict
  and reason, the first full run's result and time, any node behaviour a
  test exposed (reported, not fixed), and the questions still open,
  numbered.
