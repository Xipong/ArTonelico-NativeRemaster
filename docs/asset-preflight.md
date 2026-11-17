# Read-only PC asset selection

Before supplying explicit IDs to the standalone importer, inspect a bounded
catalog selection by case-sensitive **logical-name** prefix:

```
python tools/asset_preflight.py --catalog catalog.json --prefix res/TIM/font/
```

Or repeat `--asset-id at1:<full-id>`. IDs and prefixes cannot be mixed. Selection
order follows the catalog, not argument order. Prefixes are literal strings, not
wildcards or paths to open. No implicit select-all is provided. Overlapping
prefixes select each catalog row once. Unknown IDs, duplicate IDs in the catalog,
empty selections and more than 4,096 selected entries fail explicitly.

The report contains readable logical names, stable IDs, output paths, codecs,
encoded/decoded sizes and rejected-row reasons. It applies the importer's existing
path/identity/hash-shape/size/overlap rules, including case collisions and the
64 MiB per-asset limit. The snapshot aggregate budget is reported separately;
importing editable files and retaining all bytes in an immutable snapshot are
not equivalent operations. Unsupported codecs/containers are not guessed.

This tool opens **only the catalog**, using the existing bounded no-follow reader
(maximum 8 MiB). It does not open the RPK, scan payloads, decompress, write a plan
file or export any assets. It still works if the source is unavailable. Therefore
`source_verification` is always `not_performed`. A metadata-valid selection is
NOT an authenticated source, import receipt, decoded format validation or promise
that import will succeed. CLI exit 0 means a report was emitted, not that all
rows were eligible. Inspect `metadata_selection_valid`, `selection_conflicts`,
row statuses and `fits_directory_snapshot_budget` explicitly.

The actual importer must independently revalidate the supplied catalog against
the original source and verify every encoded/decoded digest before publication.
Do not feed this report into a trust decision or use it to bypass those checks.
No new gameplay backend, source image rewriting or texture/model conversion is
introduced. Catalogs and reports can contain game-specific metadata; keep them
private with extracted assets. The public tests use only synthetic catalogs.

Ship `asset_preflight.py` with the existing `asset_directory.py` and its sibling
codec/filesystem dependencies. No audio stream, clock or lease API is reused.

## Windows read-only planning via stdin

`--catalog -` reads at most 8 MiB of JSON from standard input instead of opening
a catalog pathname. It applies the same duplicate-key and metadata checks. The
path-based mode is unchanged and still uses the Linux/WSL filesystem adapter.
For Windows Command Prompt (CMD), a normal Python installation can supply bytes
through standard input redirection:

```bat
py tools\asset_preflight.py --catalog - --prefix res/TIM/font/ < catalog.json
```

The shell, not this tool, opens the redirected input. No no-follow or file-owner
guarantee is made for that shell operation. The supplied stream is untrusted
metadata, not source authentication. Prefer raw input redirection rather than
text pipelines that can change JSON encoding. Keep all sibling Python tools
beside this script. Report output uses JSON escaping and is metadata only.

The stdin entrypoint and bounded/error behavior were tested in Linux, including
an injected Windows platform value with filesystem calls forbidden. No Windows
machine was available for an actual CMD/Python run. This is a platform-independent
read-only entrypoint, **not native Windows asset import support**. The importer
still requires Linux/WSL; a real Windows filesystem implementation must separately
verify handle ownership, reparse-point refusal and atomic no-clobber publication.
