# GIP-NNNN: <Title>

**Status**: drafted | accepted | implemented | rejected | withdrawn
**Created**: YYYY-MM-DD
**Source**: <optional — the discussion, issue, or document this record was derived from>

<!--
ADR-style GIP skeleton.

BEFORE COPYING THIS FILE: reserve the ID in doc/bng/gip/README.md. That table is
the number allocator and the only place status is recorded — the Status line
above is a mirror for standalone readers, and if the two disagree the table
wins. Then copy this to doc/bng/gip/GIP-NNNN-<slug>/README.md.

Fill each section; delete guidance comments and any section that genuinely does
not apply. House rules:
  - Normative statements use RFC 2119 keywords in CAPS: MUST, MUST NOT, SHOULD, MAY.
    Reserve them for real requirements; use plain prose for rationale.
  - Pin consensus-critical values exactly (hex, byte layout, sizes with units). Never
    leave one "TBD" in an accepted GIP — if unknown, it lives under Open Questions.
  - Put wire formats, formulas, and step algorithms in ```text fences.
  - State a rule, then justify it in the next sentence.
  - Link shared workflow/build/style docs; do not paste them in.
-->

## Companion notes
<!-- Optional. One bullet per sibling file, each saying what it covers. Omit if none. -->

- [`some-note.md`](some-note.md) — what this companion document defines.

Shared build and test workflow guidance lives in `doc/bng/development/README.md`.
Hard-fork vector and serialization guidance lives in `doc/bng/development/hard-fork-notes.md`.

## Abstract
One dense paragraph, present tense, stating *what changes*. No motivation, no selling.

## Motivation
Why the change is needed, and why now. Enumerate the concrete purposes:

- purpose one
- purpose two

Call out fork-specific concerns when relevant (network isolation, replay risk,
consensus-split risk, operational safety, data loss).

## Goals
<!-- Optional. Delete if the Abstract already bounds scope. -->

- what this proposal sets out to guarantee

## Non-goals
<!-- Optional but recommended when scope is easy to over-read. -->

- what this proposal explicitly does NOT do

## Specification
Normative description of behavior and constants. Break into numbered subsections;
open each with a one-line framing sentence, then state rules as bullets.

### 1. <First rule area>
Framing sentence.

- Rule stated with MUST / SHOULD / MAY.
- Rationale for the rule follows the rule.

Serialization layouts, formulas, and algorithms go in fences:

```text
version | prev_block | merkle_root | time | nBits | nonce
```

### 2. <Second rule area>
Constants are pinned to exact values:

- identifier: `some.blob`
- size: `16 MiB` (`16777216` bytes, `2^27` bits)
- SHA256 digest: `<hex>`

## Backwards Compatibility
What breaks, what stays compatible, and any migration requirements.

## Security Considerations
Threat-model changes, new attack surface, and mitigations. Include resource bounds
(allocation limits, rate limits) for any new verifier or serving surface.

## Deployment / Activation
How the change rolls out, as an ordered list (flags, staged environments, activation
height/time, compatibility windows):

1. implement behind a feature flag on regtest
2. deploy verification and deterministic test fixtures
3. activate on a dedicated BNG test network at a fixed height/time
4. only then consider mainnet activation

## Reference Implementation
The real files/modules to change and the tests to add:

- `src/<module>.*` for <what>
- functional and unit tests covering <what>
- any tooling needed to regenerate vectors

## Test Plan
Concrete coverage. Name the suites; use the shared build and test instructions in
`doc/bng/development/README.md`.

Unit tests MUST include:

- deterministic vectors with exact serialized byte order
- mutation tests for each field / ordering

Functional tests MUST include:

- <end-to-end scenario> and rejection of the wrong case with reject reason `<reason>`

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build --parallel
ctest --test-dir build -R <relevant_suite> --output-on-failure
```

## Open Questions
Every unresolved decision, each phrased as a question. These MUST be resolved (values
"frozen") before Status moves from drafted to accepted.

- What exact value should `<constant>` take?
- <other open decision>

## Changelog
Dated bullets mirroring status transitions.

- YYYY-MM-DD: drafted
- YYYY-MM-DD: accepted
