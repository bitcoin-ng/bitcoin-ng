# Inconsistencies

Contradictions and stale claims found across `doc/**`. Each finding names
where it is and what it contradicts; it is removed when the contradiction is
gone.

## INC-01 — GIP-0003's status

The [GIP index](../gip/README.md) lists GIP-0003 as `accepted`; the README of
[GIP-0003 on the CTAM server 1.0](../gip/GIP-0003-mem-hard-ctam1/README.md)
says `architecture`, which is not one of the index's five status values. The
index is right by its own rule, and the README's mirror is out of step.

## INC-02 — GIP-0005's title prefix

The README of GIP-0005 is titled `BNG-0005: Script Reserved No-Op Opcodes`;
every other GIP and the template use the `GIP-NNNN` prefix.

## INC-03 — A missing page of functional tests

GIP-0003's [tests README](../gip/GIP-0003-mem-hard-ctam1/tests/README.md)
lists `functional-tests.md`, "every functional test the same way" as the unit
page, and links to it. The file does not exist.

## INC-04 — Source links written relative to the wrong directory

GIP-0002's `prevent_replay_attack_with_sign_forkid_in_bch.md` and GIP-0001's
`changelog/bip32.md` link source files as `src/...` relative to their own
directory, so every one of those links is broken. The BCH note also names
files BNG does not have, such as `src/consensus/activation.cpp`.

## INC-05 — Broken links in the archived GIP-0003 and in `doc/ctam/`

About 180 relative links under `doc/gip/archived/GIP-0003-dual-mining-difficulty/`
were written before the GIP moved into `archived/`, and no longer resolve; the
archive is a record, and its links are kept as written. About 25 links in
`doc/ctam/` point at pages of that GIP or of the archive server that are gone;
rewriting `doc/ctam/` is issue [0018](../issues/0018-bng-ctam-docs-to-1.0.md).

## INC-06 — Core's release process names a file not in BNG's tree

[`legacy/release-process.md`](../legacy/release-process.md) links
`/src/headerssync.cpp`, which is not in BNG's tree.
