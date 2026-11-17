# Battle typography: verified source boundaries

The pinned SLPS-25604 ELF identifies texture registry ID **785** as
`res/TIM/battle/AT_BATTLE.tm2` (registry at `0x49c370`, name pointer at
`0x49c378`). This is distinct from command-label atlas **790**,
`AT_RING_MOJI.tm2`.

Within atlas 785:
- Eight character-name sprites use table `0x49d970`, 20 bytes per record,
  each 64x18 logical pixels.
- HP uses record `0x49da10`, rectangle `(192,85,26,14)`.
- MP uses record `0x49da24`, rectangle `(218,85,28,14)`.

The verified binding proves where the game selects these already-rendered
caption images. It does **not** identify the font used to author them, provide
a full reusable alphabet, or establish matching Cyrillic glyph outlines.
Do not derive a supposed original Cyrillic font from the letters H/P/M alone.

The localization manifest associates this atlas with `fpack/battle.fp`, root
ordinal 2355/member ordinal 11, compressed extent offset 1256851456, size 10267,
SHA-256 `2274371ef3cb1ed2f320950b87552738709c7bd284e5c0a2dce9097a8590a15e`.
A manifest association is not verification of the original compressed bytes.
The existing x4 localized DDS is a replacement and must not be relabeled as an
original glyph source, even if its HP/MP region appears unchanged.

## Repeatable metadata-only audit

```text
python tools/inspect_battle_typography_sources.py --elf <retail-boot.elf>
```

Optional `--localization-manifest <manifest.json>` independently checks the
source metadata. Optional `--original-atlas-extent <AT_BATTLE.tm2.lzr>` verifies
exact compressed extent size/hash without unpacking or publishing it. Output is
JSON metadata only. The tool neither modifies inputs nor exports game pixels.
There is no hash-bypass option. Keep proprietary inputs outside Git.

This audit has been run against the pinned 9,974,324-byte retail ELF and supplied
localization manifest: eight name and two HP/MP bindings matched. The original
compressed atlas was not supplied to that run, so original-pixel/complete-font
and live-game validation remain false. The available Rodin em13 native battle
names remain a stylistic replacement, not a proven 1:1 reconstruction.

A faithful next comparison needs the verified original atlas decoded locally,
matched original/replacement crops, and an actual battle-frame comparison at
the chosen target resolution. Even that would prove selected caption fidelity,
not general full-font coverage. In-game geometry issues can independently be
investigated with [the opt-in geometry trace](caption-geometry-trace.md).
