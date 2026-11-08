# Error classes

Every failing test gets exactly one class: the layer where the fix belongs, not
the place the failure shows. `tools/overview.py` assigns a class by matching
the failure's signature; [`ledger.tsv`](ledger.tsv) fills in by hand what the
rules leave `UNKNOWN`. A class says where to look; the root cause, in
[`causes.md`](causes.md), says what to change.

| Class | The fix belongs in | Typical signature |
| --- | --- | --- |
| `API` | the node's client, to match ctam's contract (`doc/api/` in ctam) | `CTAM /info did not return ...`, an unknown field or code |
| `ARCHIVE` | a test or helper that still speaks the archive server: port it or delete it | `ctam_trunk_identity`, `trunk_hash`, `keep_branch`, `/branches` |
| `FIXTURE` | hard-coded data written before the header change or before CTAM hashing: blocks in hex, hashes, vectors, caches, assumeutxo data | a merkle root that no longer extracts, an unrecognised assumeutxo hash |
| `CLIENT` | how the node uses the server: verify by connect, lineage repair, mining by nonce ranges, startup | `parent-not-connected` where the node should have connected the lineage |
| `PARAMS` | a test's assumption about chain parameters: retarget interval, epoch length, cache length | `RETARGET_INTERVAL = 4` against 1008-block periods |
| `CONSENSUS` | a consensus assertion the node now disagrees with; decide which side is right before changing either | `bad-ctam-major`, `bad-diffbits`, chainwork |
| `SERVER` | ctam itself: it crashed, hung, or answered against its own contract; reported to ctam, not patched here | connection refused mid-test, a server log error |
| `INFRA` | the harness, the build or the environment | an import error unrelated to the archive, a port in use |
| `TIMEOUT` | undecided until the slow step is known; reclassified once it is | the test or the runner timed out |
| `FLAKE` | nowhere yet: the test passed on a re-run of the same tree; tracked, not fixed first | different result on re-run |
| `UNKNOWN` | not looked at yet | anything the rules do not match |

## Cost

The ledger also prices each fix, so cheap ones go first:

| Cost | Means |
| --- | --- |
| `cheap` | a rename or a one-place change; minutes, no design question |
| `medium` | several places or regenerated data; hours, no design question |
| `deep` | a design question to settle first, or a rewrite of a test against the CTAM server 1.0 |

## Statuses

`pass`, `fail`, `timeout` and `skip` are what the runner reports. A suite that
cannot start at all, as when the functional suite's cache cannot be built, has
no per-test status: its report says the run was blocked and why.
