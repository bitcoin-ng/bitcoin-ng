# ARCHIVED — block height in the BNG header, and the rewind window

**Split 2026-08-03. Not normative.**

This document bundled two changes because they shipped together: adding a 4-byte absolute height to
the block header, and raising the CTAM rewind window from 16 to 288. They are different subjects and
are now specified separately.

## Where the content went

| Was | Now |
|---|---|
| §1 summary, §2 motivation and the "it is a claim, not a proof" fence, §2.3 why 32 bits, §2.4 BIP34 | [`../spec/04-header-format.md`](../spec/04-header-format.md) §1–§2 |
| §3 header layout and field semantics | [`../spec/04-header-format.md`](../spec/04-header-format.md) §1–§2 |
| §5.1 the `bad-height` rule, §5.3 the BIP34 cross-check | [`../spec/04-header-format.md`](../spec/04-header-format.md) §3–§4 |
| §5.2 batch prefiltering: consecutiveness, and claimed-height tuple selection | [`../spec/04-header-format.md`](../spec/04-header-format.md) §6, [`../spec/07-p2p-headers.md`](../spec/07-p2p-headers.md) |
| §5.4 what must never trust the claimed height | [`../spec/04-header-format.md`](../spec/04-header-format.md) §5 |
| §6 compatibility and the chain reset | [`../spec/04-header-format.md`](../spec/04-header-format.md) §7 |
| **§4 the rewind window: why 288, costs, regtest, segmentation** | [`../architecture/10-trunk-and-branches.md`](../architecture/10-trunk-and-branches.md) §4–§6 |
| §4.2.3 the 2026-08-01 measurements | [`../architecture/10-trunk-and-branches.md`](../architecture/10-trunk-and-branches.md) §4.1 |
| §7 implementation phases 0–8 | [`../ChangeLog.md`](../ChangeLog.md) §1.6, §2.3, §3, §6.1 |
| §8 test plan | [`../tests/README.md`](../tests/README.md) |
| §9 open questions Q1–Q4 | Q1 closed; Q2 → `STATUS.md` X-01; Q3 → X-02; Q4 → GIP-0009 |

## Numbers worth not re-deriving

- **288 is Core's `MIN_BLOCKS_TO_KEEP`** — two days at a 10-minute target — adopted so the BNG rewind
  runway and the Core prune runway fail at the same depth. 2048 was considered and rejected.
- **32 bits, not 16 or 24.** Four bytes buys a field with no encoding at all: no height epoch, no
  nearest-wrap decode, no ±32,768-block validity window, no advisory-only fence around every
  consumer, and no class of tests writable only against synthetic chains.
- **The journal costs ~460 B per overlay entry, not ~70 B** — measured, 6.4× the estimate. The
  entry-*count* model was confirmed.
