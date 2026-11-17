# Read-only editable-workspace audit

```
python tools/asset_workspace_audit.py --workspace pc-assets --catalog catalog.json
```

The tool reads one `DirectorySnapshot` through its retained no-follow directory
handle. It does not reopen `workspace.json` to build a separate report. Snapshot
entries contain immutable ID/path, original catalog size/digest and captured
size/digest metadata; payload ownership remains with the snapshot. Files renamed
or changed after capture do not rewrite that report.

Selected absent files are reported as missing, with no captured digest. A changed
digest means only that the captured bytes differ from the original catalog. It
does **not** establish texture/script/model validity, game compatibility, trusted
origin of an edit or safe native runtime use. An unchanged digest does not verify
the RPK again. Unselected files are not inventoried. The caller still supplies
the trusted original source catalog; a workspace cannot grant new identities.

Existing symlink refusal, path/identity/bounds checks, 64 MiB per-file and 128 MiB
snapshot limits apply without relaxation. Malformed or empty selected files fail
capture as before, rather than producing a misleading successful audit. The
report is metadata-only; it contains no asset payload bytes and writes no files.
It can still contain private game-specific metadata, so keep it local.

This is Linux/WSL tooling using the existing filesystem adapter, not a native
Windows implementation or gameplay backend. Tests cover changed/resized and
missing files, immutable report fields, one manifest read, directory renaming
during capture, actual CLI no-write behavior and the previous snapshot regressions.
