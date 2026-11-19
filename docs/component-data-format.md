# PC component game data

On Linux/WSL with Python 3.11+, convert a supported retail ISO or an existing `AT1PAK01` to a **new** directory in an existing parent:

```sh
python3 tools/build_component_data.py --source /path/to/retail.iso --destination /path/to/game-data
python3 tools/build_component_data.py --validate /path/to/game-data
```

The producer needs room for one logical disc plus small indexes and filesystem overhead. It opens the input read-only, streams it into a private sibling stage, validates the stage, and renames it without overwriting an existing destination. Do not edit the input or component directory during either operation. The validator does not require the original source.

| ISO member | Component path |
| --- | --- |
| Boot ELF (`SLPS_256.04;1`) | `boot.elf` |
| `SYSTEM.CNF` and `MODULES/...` | `system/SYSTEM.CNF` and `system/MODULES/...` |
| `RPK.BIN` | Logical `assets/RPK.BIN`; native PLAYER files under `assets/rpk/` |
| `MOVIE/...` | `movies/...` |
| `VPACK/...` | `audio/voice/...` |
| `SOUND/...` | `audio/...` |
| Bytes outside named file extents | `_disc/gap-<n>.bin` in disc order (starting at 0) |

The importer preserves component bytes unchanged. Gap files preserve filesystem metadata, padding and any other bytes not covered by named file extents. There is no second ISO or PAK in the output. Native PLAYER export uses [source-named RPK files and the exact byte-range sidecar](installed-rpk-assets.md) rather than including a physical `assets/RPK.BIN`. Separately the export replaces the physical retail `STREAM.AFS` file with [named ADX tracks and its compatibility sidecar](installed-stream-audio.md). Neither conversion modifies the import.

Place the resulting `game-data` beside the Windows launcher or pass `ArTonelico.exe --game-data <directory>`. The runtime reads those files directly. ISO and AT1PAK01 are inputs only to the offline importer; neither is a game launch or PLAYER packaging option.

## Index and offline admission

`disc.at1layout` is ASCII, LF-terminated. It starts with `AT1LAY01`, then `<logical-bytes>\t<logical-sha256>`, then one `<offset>\t<size>\t<sha256>\t<relative-path>` row per nonempty extent, in logical byte order. `\t` denotes a literal tab. Each row covers its entire logical component starting at file offset zero, including the virtual RPK and `STREAM.AFS` extents in a split install. Rows cover the disc exactly. Index size is limited to 1 MiB and 4096 extents; logical size is bounded at 16 GiB and pinned to the supported retail image.

`manifest.json` records schema `2`, kind `at1-native-game-data`, format `AT1LAY01`, retail identity and the ordered extent inventory followed by the index entry. Offline validation verifies the inventory and the exact directory tree, reparses ISO9660 via the logical extent mapping, and recomputes each file SHA-256 and the pinned retail disc and ELF SHA-256. The validation result also includes the measured manifest size and SHA-256. Optional root-level `fonts.at1res` or `fonts.at1res.d` adjuncts are owned by the resource exporter and not part of this inventory.

## Runtime file access and compatibility

`disc.at1layout` is the runtime authority for the installed file roster; it is not a list of shell paths to search. The mount checks bounded index syntax, contiguous coverage, portable paths and case aliases, sector alignment of named files, and exact sizes on regular files opened without following filesystem redirects. Only mapped names in the index are visible to the guest. `_disc/gap-*.bin` is private compatibility data. `manifest.json` and payload hashes are checked by the **offline validator**, not rehashed at mount; an installed mount is not a content snapshot. Keep the directory unchanged while running.

| Runtime consumer | Reads |
| --- | --- |
| Boot identity and ROM region | `system/SYSTEM.CNF`. `BOOT2` names `cdrom0:\SLPS_256.04;1`; the native host separately verifies the actual external ELF bytes it loads. |
| IOP reboot, module loading, LOADFILE | Bounded whole named file, including `system/MODULES/IOPRP300.IMG`. |
| Ioman and EE FILEIO descriptors | File-relative reads on a mounted component, including virtual RPK/AFS streams. Seeks change only the descriptor's position, reads clamp at EOF, and a failed staged request does not publish partial bytes. Old saves reattach descriptors by exact original LBA and size; no save-format change. |
| Optional localized text RPK source | Reads the logical `assets/RPK.BIN` extent by file-relative offset. Startup checks the complete original EVD bytes for each distinct event referenced by the translation package, not the whole archive. Full byte verification remains with offline validation. |
| Guest directory lookup / IOMAN `getstat` | Native catalog for all 14 visible retail directories. It preserves the original directory sizes and LBAs without reading the PVD or walking ISO records. The catalog is selected by SHA-256 of the actual 12,989-byte `disc.at1layout`, not its declared disc hash; unrecognized layouts receive no retail directory entries. RPK splitting does not change that index identity. |
| Cinematic SFDs delivered to EE | [Pinned movie catalog and file-relative streaming](native-movie-streaming.md). The guest CDVDFSV protocol is unchanged; mixed packets retain exact neighboring bytes. |
| Genuine CD/DVD LBA reads | Original sector bytes via the component extent view, including padding and gaps. Offline import/validation and the explicit logical-disc test oracle can still parse ISO9660. |

Linux test: `pytest -q tests/test_installed_file_io.py tests/test_component_disc_reader.py`. Set `AT1_INSTALLED_TEST_DATA` to a read-only retail component directory for the retail case. The original unsplit positioned-read witness observed the retail mount plus BOOT2 read **12,989 bytes of index and 55 bytes of CNF**, with no ISO directory or ELF payload reads at that seam. IOP reboot read exactly **275,345 bytes** from its image. Unaligned reads requested 64 bytes in one positioned read, and a request extending past EOF requested only the last 7 bytes. The first `SOUND/STREAM` directory query used to read 16 sectors (32,768 bytes) from `_disc/gap-0.bin`; now all 14 directory queries together issue zero positioned payload reads after mount. Each returned size and LBA matched a separate reading of the original directory records. These are I/O counts, not game startup or gameplay timings.
