# Installed RPK assets (retail SLPS-25604)

The native PLAYER's physical RPK payload is `game-data/assets/rpk/`. It contains
2,805 ordinary files with their original ELF path spelling (for example,
`Event/1.evd` or `fpack/font.fp`) and one compatibility file,
`rpk.layout.bin`. Do not ship a regular `game-data/assets/RPK.BIN` alongside
that tree. The **logical** `AT1LAY01` row stays `assets/RPK.BIN` at ISO byte
`528592896`, length `1366632448`, SHA-256
`d8de9ee3f846e7e5db2561a25f355742c118916fe08815731a21be607e3c7784`.

## Source and byte coverage

The pinned `2f0a3fe2…` boot ELF stores 2,805 little-endian triples at file
offset `0x2e7d88`: `(name_va, RPK_relative_sector, unpadded_byte_size)`.
Each source file is copied from `sector * 2048` for exactly `size` bytes.
No member is decoded, recompressed, renamed, or inferred from an extension.
Nested FP tables, compressed payloads, and RPK entries whose bytes happen to
contain media are opaque. This does not change the separate audio or movie
subsystems. The admitted root table is already sorted and has no overlapping
ranges or path aliases; the splitter refuses inconsistent geometry or Windows
path aliases rather than assigning arbitrary precedence. It does not rewrite
any references or aliases inside members.

The 2,805 slices cover 1,364,449,936 bytes. The remaining 2,182,512 bytes are
2,030 nonempty alignment gaps, all observed zero on the pinned input. The
producer copies the gaps anyway, not an assumed sequence of zeros. The
compatibility file is exactly 2,287,762 bytes:

1. 105,250 table bytes: `AT1RPK01\n` followed by exactly 2,805 ASCII rows
   `offset<TAB>size<TAB>relative/path<LF>` in original byte order.
2. 2,182,512 complement bytes: every uncovered byte, packed in increasing RPK
   order. No named payload is duplicated in this file.

The file SHA-256 is
`b738b5a0b108880637301bca08390803ab7ca1d21b91e70a77fdf7211c1aea5d`.
Total physical payload is the original RPK length plus 105,250 metadata bytes
(before filesystem allocation or ZIP compression).

## Offline streaming contract

[`tools/install_rpk_assets.py`](../tools/install_rpk_assets.py) owns the
projection. `plan_original(read, elf, output=None, logical_hash=None)` accepts
actual ELF bytes and an exact archive-relative `read(offset, count)` in
requests of at most 1 MiB. `scan_original(source, elf, ...)` adapts a no-follow
opened regular-file stream. Both return `(compat, receipt)`. `receipt['files']`
contains ordered member records `{path, size, sha256, offset}` plus one
`{path, size, sha256}` record for the compatibility file. Paths are relative to
`assets/rpk`. The producer pins both complete input digests and optionally
updates the caller's full-disc hasher in original RPK order. `output(name)` is
optional: when supplied, write the members and compatibility file to a fresh
owned stage and discard it on failure.

For PLAYER export from an unsplit component source, consume the plan once:
stream each member's exact verified slice directly into
`game-data/assets/rpk/<path>`, add the returned `compat` bytes as
`game-data/assets/rpk/rpk.layout.bin`, and omit the physical `RPK.BIN`. Keep
that logical row/manifest binding and the rest of the component offsets and
payloads. No intermediate full-RPK extraction is required. For an already
split source, use `InstalledRpk(compat).files` for the exact expected physical
roster and `.verify(open_member, logical_hash)` to reconstruct and hash the
entire RPK in bounded chunks. `open_member(name, size)` is a context manager
that opens the validated regular member or ZIP entry at byte zero; verify
its size and roster using the enclosing package authority. The receipt uses
the same shape either way. `InstalledRpk.read(offset, count, open_member)`
provides offline random access when the canonical disc parser needs it.

## Native reader contract

[`at1_installed_rpk.hpp`](../native/at1_installed_rpk.hpp) and its exact runtime
mirror implement `ps2::at1::installed_rpk::Bank<Handle>`. Select it only for
`matches_component(path, offset, size, sha256)`. Route both absolute disc reads
and file-relative component reads through that same backing, preserving the
layout ordinal, guest name, LBA, and EOF behavior. That keeps raw sector reads,
Ioman/FILEIO descriptors, save reattachment, and the optional text RPK reader
on one backing; none needs a physical `RPK.BIN` in the PLAYER.

Construct the bank with `Bank(open_child, inspect_file, read_file)`:

- `open_child(name)` takes a slash-separated path relative to `assets/rpk`
  and returns an owning handle. Its closure must retain the mount's no-follow
  authority for the bank's lifetime, including beneath every nested directory.
  Do not capture an admission-local reference or use a plain path open.
- `inspect_file(handle)` checks a readable regular, non-reparse file and
  returns `FileInfo{size, device, inode, write_time, change_time}` from the
  handle. Use volume/file IDs and a write stamp on Windows (`change_time = 0`
  is allowed there); use device/inode and modification/change times on Linux.
- `read_file(handle, offset, char*, size)` is an exact positioned read or
  throws. Invoke `Bank::read(offset, out, size)` under the existing layout
  lock; it returns `size` or throws. A failed read may dirty `out`; the
  existing guest-facing staging boundary still controls publication.

The bank authenticates the compatibility file before opening any member,
validates each regular member and size once at admission, and retains only
its stamp. It reopens at most one member at a time and checks that stamp
before and after reading. It does not hash the payload at mount or on every
seek; the offline reconstruction verifies complete content. As with other
installed components, treat mounted payloads as immutable; this is not a
snapshot or a defense against a writer able to spoof file identity/stamps.

For a complete verification pass, `Bank::scan(buffer, sink)` visits the exact
original byte stream, including the pinned gaps, while retaining only the
current member handle. It opens each member once per scan and checks the
admission identity before and after every chunk and again before closing it.
Exceptions from opening, reading, inspection or the sink release that handle.
Every new scan reopens members; no hash receipt or trusted content cache is
created. The sink consumes each span synchronously under the layout lock.

## Focused verification

From the source tree (Linux/WSL), point `AT1_RPK_SOURCE` and `AT1_RPK_ELF` at
private read-only retail inputs and run in owned temporary storage:

```sh
agent-storage run --task at1-rpk-retail -- env \
  AT1_RPK_SOURCE="$ORIGINAL_RPK" AT1_RPK_ELF="$ORIGINAL_ELF" \
  python3 -B -m unittest discover -s tests -p test_installed_rpk_assets.py -v
```

The opt-in differential stages a fresh split tree, then compares every native
virtual byte and both edges of every member with the original using the
shipping header under a 32-FD limit. The controls cover nonzero gaps, corrupt
compatibility and payloads, unsafe names, symlink and same-size file swaps,
short members, and EOF. This qualifies the splitter and backing reader, not a
full PLAYER build or gameplay run.

### Localized startup scan

Localized text still authenticates all **1,366,632,448 original RPK bytes** on
each requested cold boot and compares the unchanged retail SHA-256. The native
mount now supplies its complete sequential byte stream to that hasher. A scan
opens each of the **2,805 members once**, rather than reopening a member for
each 64 KiB hash request. The hasher uses a bounded 1 MiB heap buffer and the
Windows CNG provider; it creates no persistent hash cache. Random gameplay
reads keep their existing per-request admission checks.

The `[at1-text-bind]` log line reports `rpk_sha256_ms`, exact `bytes`, and
`reader=sequential` for the installed scan. A failed, empty, short or oversized
scan fails source authentication; it is never resumed through another reader.
This removes redundant handle opens and directory validation. Actual startup
time still depends on the installation and storage; the previous 128-second
Windows measurement is not a post-fix benchmark.

Without retail inputs, run `test_installed_rpk_scan.py`,
`test_text_source_hash.py`, and `test_component_disc_reader.py` for real-file
traversal, independent SHA-256 checks and the mounted scan boundary. The
bootstrap fixture also checks selection of the scanner from the actual host
call. The opt-in retail differential above now checks the complete scan and
its exact per-member open count against the source RPK.
