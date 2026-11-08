# Keeping the API copy in step

The five pages in this folder are `doc/api/` of the ctam repository, copied at
ctam 1.0.0 (commit `c4ef4d8`, 2026-11-08). Two things differ from the source:

- the [README](README.md) carries a version banner;
- a link that leaves `doc/api/` there, into ctam's wiki, proposals or issues,
  is written here as the file's path in the ctam repository, since those
  files are not copied.

Nothing else is adapted. Where a page and ctam's server disagree, the server
(`src/server.rs` of the ctam repository) decides, and the disagreement goes
back to ctam, not into this copy.

## Refreshing

```bash
cp <ctam>/doc/api/{README,admin,blocks,mining,open-questions}.md doc/ctam/api/
# re-apply the banner and the link rewrite above
diff -r <ctam>/doc/api doc/ctam/api
```

Then check [the client page](../README.md) and `src/crypto/ctam_client.h`
against any route, field or `code` that appeared or went.

## Checking a running server

```bash
curl -s http://127.0.0.1:8080/info | jq '.ctam_version, .network_s0_hash'
# "1.0.0", and the network identity BNG derives from its chain parameters:
# d0b3eb3254f24b7f2854fe9c63614f8bf08009f825f48ab7c5462f9f36034ac7
```
