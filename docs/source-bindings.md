# Source bindings for vendored runtime and GS

Runtime and GS sources now live under the project's Git root. A scoped source
identity must therefore use paths relative to `upstream/runtime` or `upstream/gs`
and exclude unrelated working changes elsewhere in the repository. A committed
native module is still a source dependency even when it is absent from Git diff.

`tools/source_tree_binding.py` provides that distinction. It records every tracked
and nonignored untracked regular file in the selected subtree. It does not alter
the index, stage changes, write sources, or authorize replacement of an existing
legacy patch-verification gate.

## API

```python
from source_tree_binding import capture, validate

snapshot = capture(runtime_root)
identity = validate(runtime_root, snapshot)  # also accepts a JSON file path
```

The strict `at1-source-tree-v1` snapshot contains:

| Field | Meaning |
| --- | --- |
| `base_revision` | Exact Git HEAD commit, including for a nested source root |
| `root_prefix` | Git-relative source root, such as `upstream/runtime`; empty at repository root |
| `files` | Complete scoped inventory of relative POSIX paths and SHA-256 content digests |
| `diff_sha256` | Digest of the scoped binary Git diff against HEAD, with renames disabled |

`validate` returns `revision`, `root_prefix`, `diff_sha256`,
`binding_format`, and `manifest_sha256`, plus two deliberately distinct maps:

- `source_files` contains **all** verified source files. Build/export dependency
  checks use this map, including for already committed native modules.
- `modified_files` contains only actual scoped Git changes and nonignored
  untracked files. It remains empty for a clean committed subtree.

`manifest_sha256` hashes the canonical JSON snapshot, tying the complete source
inventory, source root, revision and diff together. Absolute machine paths are
excluded: an identical checkout at the same Git-relative root can reproduce the
identity. The manifest is a content binding, not a signature or a substitute for
reviewing a source change.

## Command line

Use a fresh output directory outside the bound source root:

```sh
python tools/source_tree_binding.py snapshot --root upstream/runtime --output /tmp/at1-runtime-source.json
python tools/source_tree_binding.py check --root upstream/runtime --binding /tmp/at1-runtime-source.json
python -m unittest discover -s tests -p 'test_source_tree_binding.py' -v
```

`snapshot` refuses existing output files and output inside the source root.
`check` is read-only. Capture after committing the intended base revision; a new
commit, even one affecting only the parent project, requires a new snapshot.
Uncommitted changes outside the selected subtree do not affect its identity.

## Refusals and compatibility

Validation rejects changed content, extra or missing files, a different root
prefix, revision drift, malformed/duplicate JSON fields, symlinks, submodules,
unmerged index entries, and `assume-unchanged`/`skip-worktree` flags that could hide
source changes. Source files and Git state are checked repeatedly during capture
to reject concurrent edits. Nonregular files such as FIFOs are rejected even
though Git's untracked-file listing may omit them. Ignored build products remain
outside the source inventory; tracked files remain bound even under an ignore
rule.

Deleting or renaming a path from the current HEAD is deliberately refused.
Commit an intended deletion/rename first, then capture the resulting source tree
as a new baseline. An unstaged missing file is never accepted as an omitted
source. This behavior avoids silently treating a staged rename or partial
checkout as a complete source tree.

Callers select this helper for an explicit new-format binding or their verified
clean vendored-tree path. Legacy snapshots retain their existing patch gates;
this helper does not reinterpret their `files` maps or declare them valid.
