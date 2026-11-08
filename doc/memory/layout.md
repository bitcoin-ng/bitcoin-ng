# doc/ is BNG's; Core's documentation is in doc/legacy/ — 2026-11-08

`doc/` holds BNG's own documentation, laid out as ctam lays out its knowledge
base after grem: `stack.md`, `gip/` (the ADRs), `issues/` (the Kanban board),
`memory/`, `wiki/` and `status/`, with `.hmd/` marking `doc/` as the vault
for `hql`. Bitcoin Core's documentation, unchanged from v30.0, is in
`doc/legacy/`. A new BNG document goes into one of BNG's layers, never into
`doc/legacy/` and never loose in `doc/`.

The build inputs `CMakeLists.txt`, `Doxyfile.in`, `README_doxygen.md`,
`bitcoin_logo_doxygen.png`, `README_windows.txt` and `man/` stay directly in
`doc/`, because the build and packaging read them there.

grem's control data is in `.grem/`, adopted by hand: BNG was not made by
`grem init`, so `grem upgrade` does not apply and `.gremignore` protects
everything.
