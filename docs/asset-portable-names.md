# Reserved device names in editable asset paths

This is a metadata validation fix, not a behavior-preserving extraction. The
portable asset-name guard now rejects `COM¹`, `COM²`, `COM³`, `LPT¹`, `LPT²` and
`LPT³`, case-insensitively and before extensions. The same rule applies to archive
ancestry directories as well as the final logical name. Existing ASCII device
names, traversal, forbidden characters, trailing spaces/dots and path collisions
remain rejected. No source asset is renamed or rewritten to fit the policy.

Microsoft documents these superscript digits as part of reserved COM/LPT device
names, including names followed by extensions, in
[Naming Files, Paths, and Namespaces](https://learn.microsoft.com/en-us/windows/win32/fileio/naming-a-file).
The former ASCII-only digit enumeration omitted them. The tests exercise the
string policy and the preflight/import shared validator using synthetic names.

This does **not** implement or test Windows file IO. Actual Windows import,
reparse-point handling, handle lifetime and atomic publication are still separate
requirements. No Windows machine was available for this change. Unicode names in
general are not silently normalized or rejected; only these documented reserved
stems are added to the existing guard.
