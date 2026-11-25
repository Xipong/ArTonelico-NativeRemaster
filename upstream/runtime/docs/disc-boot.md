# Start the native runner with PC component data

Import your own supported retail disc with the repository’s [component-data tool](../../../docs/content/resources/component-data-format.md). Start the native runner with the extracted ELF and its component index:

```sh
ArTonelico.exe '/path/to/game-data/boot.elf' --disc '/path/to/game-data/disc.at1layout' --window
```

Omit `--disc` to select `disc.at1layout` beside the supplied ELF. The runner requires an external ELF and an `AT1LAY01` component index. It refuses raw ISO, AT1PAK, and missing or invalid layout input. Renaming an unsupported input to `.at1layout` does not make it valid. ISO and AT1PAK are offline import sources only.

The runner reads the external ELF into a bounded buffer and authenticates those same loaded bytes against the supported retail identity. The layout names the installed `system/SYSTEM.CNF`: `BOOT2` supplies the guest’s `cdrom0:` program name, not the host filename. Boot and regular file lookups use the layout roster without reading ISO9660. Original disc bytes and sector addresses remain available for CD/DVD LBA callers; directory metadata is resolved on demand.

`--game-dir DIR` remains independent of game-data location. It selects an existing folder for recordings and default user state. `--quick-dir` and an explicit memory-card location retain their precedence. Keep the imported data unchanged while the runner is open.

## Developer/test boundary

The runtime exposes only `disc::open(path)` for an installed `.at1layout` roster. Arbitrary callback providers, ISO9660 directory traversal, dual-layer search and image-based ELF boot are retired. Synthetic CPU fixtures construct the same named component layout as PLAYER; ISO/PAK parsing remains in the offline import tools. Low-level ELF loader tests can run without mounted data, but the game entrypoint still requires installed assets.

```sh
cmake --build build/ci --target ps2discinputtest
build/ci/ps2discinputtest
python3 tests/disc_boot.py --recompiler build/tools/eerecomp --runtime build/ci/libps2runtime.a --cxx clang++
```

The first test checks valid and malformed synthetic IRX and ELF inputs; it does not mount an optical image. The second invokes the actual native host with synthetic component data, checks that valid layout admission reaches the retail ELF identity check, and checks that unsupported inputs fail before that check. The synthetic ELF is deliberately unrecognized; this is not a retail gameplay test.
