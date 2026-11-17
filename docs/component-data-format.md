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
| `RPK.BIN` | `assets/RPK.BIN` |
| `MOVIE/...` | `movies/...` |
| `VPACK/...` | `audio/voice/...` |
| `SOUND/...` | `audio/...` |
| Bytes outside named file extents | `_disc/gap-<n>.bin` in disc order (starting at 0) |

Component bytes are unchanged; no codec conversion or archive unpacking takes place. Gap files preserve filesystem metadata, padding and any other bytes not covered by named file extents. There is no second ISO or PAK in the output.

Place the resulting `game-data` beside the Windows launcher or pass `ArTonelicoLauncher.exe --game-data <directory>`. The runtime reads those files directly. ISO and AT1PAK01 are inputs only to the offline importer; neither is a game launch or PLAYER packaging option.

## Index and offline admission

`disc.at1layout` is ASCII, LF-terminated. It starts with `AT1LAY01`, then `<logical-bytes>\t<logical-sha256>`, then one `<offset>\t<size>\t<sha256>\t<relative-path>` row per nonempty extent, in logical byte order. `\t` denotes a literal tab. Each row covers its entire component file starting at file offset zero. Rows cover the disc exactly. Index size is limited to 1 MiB and 4096 extents; logical size is bounded at 16 GiB and pinned to the supported retail image.

`manifest.json` records schema `2`, kind `at1-native-game-data`, format `AT1LAY01`, retail identity and the ordered extent inventory followed by the index entry. Offline validation verifies the inventory and the exact directory tree, reparses ISO9660 via the logical extent mapping, and recomputes each file SHA-256 and the pinned retail disc and ELF SHA-256. The validation result also includes the measured manifest size and SHA-256. Optional root-level `fonts.at1res` or `fonts.at1res.d` adjuncts are owned by the resource exporter and not part of this inventory.

`AT1LAY01` preserves ISO9660 and disc offsets for compatibility. The presence of named component files does not imply that archive internals or runtime disc callers have migrated to native asset access.
