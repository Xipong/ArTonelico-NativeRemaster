# Native IRX audio: the missing retail input

The pinned SLPS_256.04 boot references `fpack/modules.fp` at root table VA
`0x3ed364`: name pointer `0x909c98`, RPK-relative sector 597831, 182272 bytes.
This is **RPK-relative**, not an absolute ISO offset. The pack's 14-entry table
at `0x3fec30` includes `modules/cri_adxi.irx.lzr`, sector 8, 35562 compressed
bytes. These are references, not proof of the module's imports or version.

The standalone Python 3 standard-library tool reads only the needed parts of
an existing `disc.at1pak`, plus the boot for identity verification:

```powershell
py .\tools\extract_native_audio_modules.py --pak .\game-data\disc.at1pak --elf .\game-data\boot.elf --output .\modules.fp
```

For a separately downloaded script, omit `tools\` from the script path. Run in
the extracted port folder. Existing output files are never overwritten. Input
files are opened read-only. Output is exactly 182272 bytes; no code is executed.
The JSON receipt records its SHA-256, logical offset and backing block extents.
This is extraction of the user's own game input, not a redistributable asset.
Do not commit the resulting pack or decompressed IRX files.

Validation checks the pinned external boot's length/SHA-256, exact pack binding,
canonical AT1PAK index/extent bounds, accessed-block CRCs, matching embedded boot,
expected ISO size/header identity and RPK extent. It deliberately does **not**
recalculate the entire disc SHA: the header hash alone is not proof of the
contents of unread sectors. Tests use a clearly synthetic sparse logical disc,
not retail module data.

## Why this input matters

[BozoEngine native IRX](https://github.com/TheBozos/BozoEngine/blob/c4fadec01b475d95d0613fe6bf74a0d778da408d/docs/native-irx.md)
provides a useful architecture: strict offline R3000 translation, bounded image
registration, native import resolution, task/RPC handling, owned transfer
buffers, and real audio completion callbacks. Its source is MIT licensed;
retain its copyright and permission notice when reusing substantial source.
The CRI_ADXI integration in another game does not prove binary compatibility
with this game's module. No Bozo source or game-derived module is copied by
this extractor.

Next gate: decompress the real module pack using the game's existing format,
record hashes, audit IRX imports/exports/relocations and translator coverage,
then adapt the required native-host services to this port's actual SIF and
audio consumers. Do not replace the transport clock, queues or save/load state
until their behavior has been compared with the existing path. Current native
ADX arithmetic/block decoding is not complete native audio playback.
