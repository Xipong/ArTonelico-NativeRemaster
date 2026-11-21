# Start the native runner with PC component data

Import your own supported retail disc with the repository’s [component-data tool](../../../docs/content/resources/component-data-format.md). Start the native runner with the extracted ELF and its component index:

```sh
ArTonelico.exe '/path/to/game-data/boot.elf' --disc '/path/to/game-data/disc.at1layout' --window
```

Omit `--disc` to select `disc.at1layout` beside the supplied ELF. The runner requires an external ELF and an `AT1LAY01` component index. It refuses raw ISO, AT1PAK, and missing or invalid layout input. Renaming an unsupported input to `.at1layout` does not make it valid. ISO and AT1PAK are offline import sources only.

The runner reads the external ELF into a bounded buffer and authenticates those same loaded bytes against the supported retail identity. The layout names the installed `system/SYSTEM.CNF`: `BOOT2` supplies the guest’s `cdrom0:` program name, not the host filename. Boot and regular file lookups use the layout roster without reading ISO9660. Original disc bytes and sector addresses remain available for CD/DVD LBA callers; directory metadata is resolved on demand.

`--game-dir DIR` remains independent of game-data location. It selects an existing folder for recordings, live translation caches, and default user state. `--quick-dir` and an explicit memory-card location retain their precedence. Keep the imported data unchanged while the runner is open.

## Developer/test boundary

`disc::open(name, size, Reader, Probe)` accepts a byte provider supplied by the caller. The Web host uses it for streamed disc bytes, and CPU tests use it for synthetic in-memory fixtures. This API does not open a host filename and is not a legacy native launch mode. Low-level ELF loader tests can run without any mounted disc; this is not a no-data option for the native game entrypoint.

```sh
cmake --build build/ci --target ps2discinputtest
build/ci/ps2discinputtest
python3 tests/disc_boot.py --recompiler build/tools/eerecomp --runtime build/ci/libps2runtime.a --cxx clang++
```

The first test checks valid and malformed synthetic guest disc data through the callback. The second invokes the actual native host with synthetic component data, checks that valid layout admission reaches the retail ELF identity check, and checks that unsupported inputs fail before that check. The synthetic ELF is deliberately unrecognized; this is not a retail gameplay test.
