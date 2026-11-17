# Captured-byte workspace inspection

`python tools/asset_workspace_inspection.py --workspace pc-assets --catalog catalog.json`

This is standalone decomposition/import tooling, not a gameplay backend. The
existing bounded DirectorySnapshot captures selected resources once. Inspection
borrows those captured bytes; it does not reopen files or the manifest, write
assets, decode pixels, select a palette, normalize alpha or create replacements.
The CLI retains the Linux/WSL filesystem restriction. Native Windows import has
not been implemented or tested. The byte-only functions themselves perform no IO.

Only the actual TIM2 magic dispatches to the existing, unchanged envelope parser.
Names and extensions do not assert a format. Missing, unrecognized, malformed
TIM2 envelope, unsupported envelope variant and inspected envelope are distinct
statuses. Unrecognized bytes remain opaque. At most 4096 picture metadata rows
per resource and 8192 across the report are inspected. The guard runs before
parser allocation; `inspection_budget_exceeded` is a tooling limit, not a
malformed-format verdict. The original parser is unchanged. Inspected metadata preserves every
picture's CLUT count/type and raw GS TEX0/TEX1 values; it is not a pixel decoder or
proof that an edited texture/model/script is usable in the game. Existing parser
limitations remain, including that envelope metadata does not establish active
palette-bank choice, alpha/blend interpretation or complete format validity.

The report separately retains original/captured digests. Changed or unchanged
bytes do not imply gameplay compatibility, and no RPK re-verification occurs.
Exit zero means the report was produced, even for missing/malformed resources;
inspect per-resource statuses. Capture errors still fail the command rather than
being disguised as format results. Output is local metadata only, but can reveal
private resource names and dimensions; do not publish it without review.

Keep this tool beside asset_directory.py, asset_filesystem.py,
artonelico_resources.py and at1_tim2.py. Source package generation inventories the
tools directory; there is no new player dependency. No original game assets are
included in tests or source delivery.
