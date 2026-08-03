# Generation Improvement Proposals (GIPs)

GIPs are how Bitcoin Next-Generation (BNG) proposes, reviews and tracks protocol and implementation
changes.

**Reserve a number in the table below before creating its folder.** Use stable IDs such as
`GIP-0001`, with the proposal at `GIP-0001-<slug>/README.md`. The slug is for humans; the ID is what
anything else refers to.

**Next free ID: `GIP-0011`.**

## Proposals

| ID | Status | Title |
| --- | --- | --- |
| [GIP-0001](GIP-0001-network-identity/README.md) | implemented | Network Identity and Rebranding |
| [GIP-0002](GIP-0002-prevent-replay-attacks/README.md) | implemented | Replay Attack Protection |
| [GIP-0003](GIP-0003-dual-mining-difficulty/README.md) | accepted | Dual Mining Difficulty |
| [GIP-0004](GIP-0004-ctam-rest-mining-interface/README.md) | implemented | CTAM REST Mining Interface |
| [GIP-0005](GIP-0005-script-reserved-noops/README.md) | drafted | Script Reserved No-Op Opcodes |
| [GIP-0006](GIP-0006-pre-genesis-checks/README.md) | drafted | Pre-Genesis Checks |
| GIP-0007 | drafted | Post-Genesis Follow-Ups — *no README yet; the folder holds only a `TODO`* |
| [GIP-0008](GIP-0008-bng-public-test-network/README.md) | drafted | BNG-Owned Public Test Network ("bngsignet") |
| [GIP-0009](GIP-0009-history-mmr-root/README.md) | drafted | History MMR Root Commitment |
| [GIP-0010](GIP-0010-cheap-work-discovery/README.md) | drafted | Cheap Work Discovery for Header Sync |

### Unreserved strays

| Folder | Problem |
| --- | --- |
| `GIP-pre-genesis-checks/` | Unnumbered predecessor of GIP-0006. **Its `TODO` differs from GIP-0006's**, so it is not a plain duplicate and needs a manual merge before deletion. |

A byte-identical `GIP-post-genesis-followups/` was deleted on 2026-08-03; GIP-0007 supersedes it.

## Status vocabulary

Exactly these five values. **This table is the only place status is recorded.**

| Status | Meaning |
| --- | --- |
| `drafted` | Under discussion. Open Questions may still be unresolved. |
| `accepted` | Agreed and being built. Every value is frozen — an accepted GIP MUST NOT contain a "TBD". |
| `implemented` | Shipped in the tree. The GIP is now a description of what exists. |
| `rejected` | Considered and declined. Kept, with the reason recorded. |
| `withdrawn` | Retracted by its author before a decision. |

Status used to be encoded in `drafted/`, `accepted/` and `implemented/` subdirectories. That was
removed on 2026-08-03: it made promoting a proposal a directory move that broke every inbound link,
so in practice it did not happen — three proposals sat in `implemented/` while their own text still
said `accepted`. **Promotion is now a one-cell edit in this table.**

Each GIP's `README.md` also carries a `**Status**:` line for standalone readers. It is a mirror, not
a second source: if it disagrees with this table, **the table is right**, and the mirror MUST be
updated in the same commit as the table.

## Repository layout

```text
doc/bng/gip/
  README.md                     this index — the number reservation table
  TEMPLATE.md                   start here when writing a new GIP
  GIP-NNNN-<slug>/
    README.md                   the proposal itself
    <companion notes>.md        optional, one subject each
```

A GIP that grows past a handful of files should organise them by subject rather than by date.
[GIP-0003](GIP-0003-dual-mining-difficulty/README.md) is the worked example: `spec/` (normative),
`architecture/`, `rationale/` (dated decisions), `analysis/` (non-normative), `tests/`, `archive/`,
plus exactly one `STATUS.md` for open work and one `ChangeLog.md` for what landed. Its README also
documents the five house rules that keep that structure from rotting — worth reading before a GIP
gets large.

## How to write a GIP

1. **Reserve the ID** in the table above, in its own commit if you like. Add the row with status
   `drafted` and the title; the link can point at a folder that does not exist yet.
2. Copy [`TEMPLATE.md`](TEMPLATE.md) to `GIP-NNNN-<slug>/README.md` and fill it in.
3. Keep the GIP about *what changes* — spec and rationale. Link shared docs rather than pasting
   them:
   - build and test workflow: [`doc/bng/development/README.md`](../development/README.md)
   - hard-fork vectors, encodings and serialization gotchas:
     [`doc/bng/development/hard-fork-notes.md`](../development/hard-fork-notes.md)
4. Resolve every Open Question before moving `drafted` → `accepted`. An accepted GIP with a "TBD" in
   it is a bug in the process.

## Implementation checklist

Use this in PRs and implementation plans:

1. Update the spec text and freeze the constants.
2. Implement the code changes.
3. Update any tests or vectors that embed network-specific literals (Base58, Bech32 HRPs, BIP32
   version bytes). A fork cannot rely on upstream literals.
4. Run targeted tests first (the unit suite for the touched subsystem), then the broader suites.
5. Record the exact commands used to validate, in the PR description.
6. Move the status cell in this table, and the mirror line in the GIP, in the same commit.

## Naming note

Folders and IDs use the `GIP-` prefix; several existing proposals title themselves `BNG-NNNN`
instead. The two refer to the same thing. New GIPs should use `GIP-NNNN` in the title so it matches
the ID everything else cites.
