# Stack

BNG is a fork of Bitcoin Core v30.0 and keeps Core's stack. Read this before
adding a dependency, picking a tool, or writing code, and keep it current when
the stack changes. Core's own conventions are in
[`legacy/developer-notes.md`](legacy/developer-notes.md); BNG's additions to
them are in the repository's `CLAUDE.md`.

## Languages

- C++20 (`CMAKE_CXX_STANDARD 20` in `CMakeLists.txt`) for the node, in Core's
  style.
- Python for the functional test framework under `test/functional/` and the
  CTAM test bootstrap, `test/ctam/ctam_server_bootstrap.py`.
- The CTAM server is a separate Rust binary from the ctam repository. BNG does
  not build it: tests start ctam's `target/release/ctam`, or the binary
  `CTAM_SERVER_BIN` names.

## Build and tests

- CMake only; there is no `autogen.sh`. Build and test commands are in
  [`development/README.md`](development/README.md).
- Unit tests under ctest, functional tests under
  `test/functional/test_runner.py`. Both need a CTAM server; how to run them
  and record a run is in GIP-0003's
  [`tests/README.md`](gip/GIP-0003-mem-hard-ctam1/tests/README.md).
- Network identity changes ripple into test vectors and encodings; see
  [`development/hard-fork-notes.md`](development/hard-fork-notes.md).

## Code conventions

- Every source file BNG adds or modifies carries the BNG copyright line, as
  `CLAUDE.md` says.
- Comments and docstrings describe the code as it is now; history belongs in
  the GIPs.
- Vendored subtrees (`src/leveldb`, `src/secp256k1`, `src/crc32c`,
  `src/minisketch`, `src/univalue`) are not edited.
