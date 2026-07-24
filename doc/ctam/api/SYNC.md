# API snapshot provenance

The nine numbered pages plus `README.md` in this folder are a **verbatim copy** of the CTAM
server's own API reference. They are not written here and must not be edited here — an edit made
locally is lost at the next refresh and, worse, silently disagrees with the daemon in the interim.

| | |
|---|---|
| Upstream tree | `ctam/doc/api/` in the CTAM repository |
| Snapshot version | **CTAM 0.4.0** (`Cargo.toml` `version`, also reported as `ctam_version` by `GET /status`) |
| Last refreshed | 2026-07-23 |

## What is adapted locally

Only cross-references. Upstream pages link to CTAM design notes that live outside `doc/api/`
(`../CXOR.md`, `../RESET.md`, `../RESIZE.md`, `../REWIND_BRANCH.md`, `../VISION.md`); those files
are not vendored here, so each link is repointed at the BNG-local page covering the same ground:

| Upstream target | Local target |
|---|---|
| `../CXOR.md` | [`../state-algebra.md`](../state-algebra.md) |
| `../REWIND_BRANCH.md` | [`../state-algebra.md`](../state-algebra.md), [`../orchestration/OUC-001-branch-rewinding/`](../orchestration/OUC-001-branch-rewinding/README.md) |
| `../RESET.md` | [`../orchestration/OUC-003-restart-reconciliation/`](../orchestration/OUC-003-restart-reconciliation/README.md) |
| `../RESIZE.md` | [`../orchestration/OUC-005-context-resize-and-stale-work/`](../orchestration/OUC-005-context-resize-and-stale-work/README.md) |
| `../VISION.md` | [`../README.md`](../README.md) |

`README.md` additionally carries the version banner and a pointer to this page. Nothing else
differs from upstream.

## Refreshing

```bash
cp <ctam>/doc/api/*.md doc/ctam/api/
# re-apply the banner in README.md and the link table above
diff -rq <ctam>/doc/api doc/ctam/api    # expect only README.md and the linked pages to differ
```

Then reconcile the **surrounding** BNG pages, which are written here and do go stale:

- [`../README.md`](../README.md) — the client call surface table and the commit/rewind semantics
- [`../ctam-branches-vs-trunk.md`](../ctam-branches-vs-trunk.md) — the branch lifecycle table
- [`../orchestration/`](../orchestration/README.md) — any use case whose status was "blocked on"
  a daemon capability that has since shipped
- [`../integration.md`](../integration.md) — what the C++ client actually calls today

A route that appears or disappears upstream is the signal that one of those needs work.
The 0.3.0 → 0.4.0 refresh, for example, retired `POST /admin/trunk/rewind` and replaced it with
`POST /branches/{key}/rewind` + pop-mode commit, which changed the disconnect and reorg
orchestrations, not just the reference pages.

## Checking a live daemon against this snapshot

```bash
curl -s http://127.0.0.1:8080/status | jq .ctam_version    # must read "0.4.0"
```

The daemon also serves its own hand-written OpenAPI spec at `/api/v1/openapi.json` when
`[rest.docs]` is enabled. That spec is maintained separately from these pages upstream, so where
the two disagree, neither is automatically right — check the router.
