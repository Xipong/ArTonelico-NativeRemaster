# Installed retail music streams

## PLAYER export

Use the [usual native PLAYER export](portable-package.md) with `--player --native-only --game-data /path/to/imported-components`, the normal runtime and launcher receipt arguments, and a fresh destination. There is no music flag or pre-conversion step. Export validates the original tree read-only and streams each ADX range straight into the ZIP without an unpacked staging copy. The ZIP contains `game-data/audio/STREAM/STREAM.AFS/<name>` and **no** monolithic `STREAM.AFS` file. An already split tree can also be validated and exported; an older runtime without the bound split reader is refused.

`disc.at1layout` and the component `manifest.json` still describe the **logical** disc. The virtual file stays at byte 1,895,225,344 (LBA 925403), with its original size and SHA-256. The PLAYER package manifest inventories the **physical** ADX files and sidecar separately. `package_port.py --verify PLAYER.zip` validates the exact ZIP roster, sizes, CRCs and file hashes while reconstructing the AFS and disc hashes in logical order. `build_component_data.py --validate` performs the corresponding check on the extracted tree without needing the original archive or disc.

The runtime opens the directory only at the exact retail AFS row. The same `Bank` supplies `Layout::read_component` and `Layout::read`, so the guest still sees one archive extent for named reads, restore and raw-LBA requests. Existing regular-file imports remain mountable; the new PLAYER always exports the split form.

## Why the original decoder remains

The main game's admitted StartAfs path (`0x3aa3c8`) resolves the archive/member through `0x39db88`. Archive 0 is `SOUND/STREAM/STREAM.AFS`; Music Hall entry numbers are not AFS ordinals (see [music-source-adapter.md](music-source-adapter.md) and [native-game-music-start-admission.md](native-game-music-start-admission.md)). Guest EE/IOP code still owns stream control and status; the CRI module's SIF/PCM transport and the original decoder/completion are not replaced. The native installed byte reader supplies the exact compressed data to existing requesters instead of guessing a PCM cursor or introducing a second playback clock.

The original 121 AFS member names, ordinal table, offsets, ADX headers and payloads are preserved byte for byte. `stream.layout.bin` is only the 26,414 bytes **outside** member extents, in increasing original offset order: AFS header, inter-member gaps, filename table and end padding. This preserves named opens, unaligned reads, CDVD raw reads including across member/gap boundaries, and archive-relative seeks without keeping a second copy of any music. No resampling, retiming, ADX re-encoding, generated WAV, or changed game/loop policy.

## Offline use (Linux/WSL)

```sh
python3 tools/install_stream_audio.py --source /path/to/read-only/STREAM.AFS \
  --output /path/to/staging/STREAM.AFS
python3 tools/install_stream_audio.py --validate /path/to/staging/STREAM.AFS
```

The output path must not exist; the tool never edits the input tree or existing data. Use a separate staging parent with room for 703,291,392 payload bytes plus small filesystem overhead. Import verifies the exact retail archive in one bounded pass while splitting; validation reconstructs the original **hash**, never an on-disk archive, and independently records every installed filename and digest. Keep the install unchanged while using it. Runtime validates the compact complement digest and member sizes; full member content authentication belongs to offline validation, as with the other installed components.

## Differential

`pytest -q tests/test_component_data_package.py` exercises a synthetic native PLAYER export and relocated validation, plus missing/duplicate/corrupt split assets. With `AT1_STREAM_AFS` pointing to the original retail archive, run `python3 -B -m unittest discover -s tests -p test_installed_stream_audio.py -v` in owned scratch storage. It compares all 703,291,392 bytes through the UBSan native `Bank` against the archive, plus 363 boundary/seek reads and all 121 ordinal-to-filename mappings. Neither check qualifies a live Windows audio device.
