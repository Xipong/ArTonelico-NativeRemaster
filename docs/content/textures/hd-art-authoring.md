# HD texture authoring

Use `tools/author_hd_art.py` from the SOURCE tree to make a standalone DDS pack for the native game. The tool runs offline with Python 3.10+, Pillow with DXT5 writing support (verified with 12.3), and NumPy. An existing keyed BC1/2/3 UNORM or tightly packed RGBA8/BGRA8 UNORM DDS is the quickest authoring input. A named original requires a PCSX2-compatible native key witness.

## Starting from an existing replacement

Run these commands from SOURCE. Put each output under an existing parent directory.

```bash
python tools/author_hd_art.py export --dds "/path/to/original-key.dds" --output /path/to/texture-input
python tools/author_hd_art.py build --dds "/path/to/original-key.dds" --scale 2 --output /path/to/artist-pack
```

The export includes an RGB PNG for editing, a grayscale raw GS alpha mask, a display preview, and a receipt. The build defaults to `--profile painted2d`: nearest RGB and alpha preserve the existing palette and hard edges. This is a safe enlargement, not invented detail. Use a reviewed `--master` to improve drawn artwork. `--profile model` selects Lanczos RGB by default for model materials; `--nearest` can override it. `--smooth` explicitly enables Lanczos for painted RGB, never implicitly for the whole pack. The build also accepts `--master /path/to/edited-rgb.png` for an image from an editor or local upscaler. For example, run a 4× Real-ESRGAN model on `source-rgb.png` and use the output PNG with `--scale 4 --master`. Keep the exact canvas and atlas coordinates throughout.

The master supplies RGB. The build uses the source alpha at the new resolution with nearest-neighbor sampling so signed-off silhouettes and raw GS coverage are retained before BC3 compression. To edit transparency, pass `--alpha-mask /path/to/alpha.png` with an 8-bit grayscale PNG at the final size. Store raw GS values in this mask. A texture with source opaque alpha 128 should normally keep 128 in the authored mask. `replacement-preview.png` maps that alpha for ordinary image viewers. BC3 compression is lossy and the game applies its usual texture and blending rules. For a reviewed master whose outlines, colours or alpha values must survive encoding byte-for-byte, select `--dds-format rgba8` on the build command. Unlike BC3, raw RGBA8 retains every colour channel even at alpha zero, and every raw GS alpha value; it costs about four times as much storage and upload bandwidth (for complete 4×4 blocks). Both outputs are limited to 8192 on either axis and 31 MiB of base payload, leaving room in the native submission arena. A large raw image can still exceed the available runtime cache budget. Use raw selectively, not as the default for an entire pack. Lossless encoding does not undo changes made during resizing, filtering or earlier lossy authoring.

## Starting from a named original

Generate the extracted catalog and then a key witness. The extractor accepts the local SLPS-25604 ELF and `RPK.BIN` extracted from the original ISO. Use a fresh catalog directory and a witness path outside it. The witness command uses a C++20 compiler on Linux/WSL and the project Vulkan headers. You can pass `--cxx` and `--vulkan-include` to use local alternatives.

```bash
python tools/extract_texture_localization.py --elf /path/to/boot.elf \
  --rpk /path/to/extracted-disc/RPK.BIN --pattern 'AT_RING_MOJI[.]tm2[.]lzr$' \
  --output /path/to/extracted-art
asset=res/TIM/battle/AT_RING_MOJI.tm2.lzr
python tools/author_hd_art.py witness --catalog /path/to/extracted-art/catalog.json \
  --asset "$asset" --output /path/to/witness.json
python tools/author_hd_art.py build --catalog /path/to/extracted-art/catalog.json \
  --asset "$asset" --witness /path/to/witness.json --scale 4 --output /path/to/artist-pack
```

Use `export` with those same catalog, asset and witness arguments to obtain PNGs before making a master. Use the catalog ID (for example `r2327-m52`) when multiple archives contain the same member name. The tool verifies the TIM2 digest against both the catalog and the witness. The CPU probe recreates a full-level indexed upload and its original palette. If TIM2 leaves the destination pitch unset, the probe allocates enough columns and uses that same pitch for upload and hash readback. This does not reconstruct the game's live layout: the renderer can use a different region, palette, pixel storage mode, or mip state. Check the target scene before treating an authored replacement as active there.

## Play and inspect

```powershell
.\ArTonelico.exe --textures "C:\path\to\artist-pack"
```

A restart rebuilds the replacement index. The output uses `replacements/<normalized-key>.dds` with one legacy BC3 level by default, or one tightly packed legacy RGBA8 level when selected. Its receipt records the source, key, output dimensions, and SHA-256 digests. A content-bound `<key>.dds.at1style` companion records the chosen profile, dimensions, native format number (3 for BC3, 4 for RGBA8) and SHA-256 of the exact base payload. Keep it beside its DDS: `painted2d` selects nearest runtime replacement sampling, while `model` retains the game's filtering. These profiles do not identify original assets or classify geometry automatically. The selected custom directory supplies the optional user HD lane for that launch. Localized artwork takes precedence on matching texture keys in Russian mode. Use a separate pack directory with one DDS per normalized key if combining multiple authored textures.


## Isolated painted atlases

Never smooth an entire UI/sprite atlas as one image. Supply `--atlas-regions cells.json` with an explicit list of `[x, y, width, height]` rectangles in **selected input** pixels (not the output or GS source size). Example for two adjacent 4×4 synthetic cells:

```json
[[0, 0, 4, 4], [4, 0, 4, 4]]
```

```bash
python tools/author_hd_art.py build --dds /path/to/original-key.dds \
  --profile painted2d --scale 4 --smooth --atlas-regions cells.json \
  --output /path/to/painted-pack
```

Each rectangle is resampled independently. Unselected space and a one-input-pixel perimeter retain nearest original RGB. An imported `--master` also contributes only cell interiors when regions are supplied. Original raw alpha remains nearest unless an explicit `--alpha-mask` is given. Coordinates/UV layout never move; rectangles must be non-overlapping, in bounds and at least 3×3. For BC3 output, edges must also align to four-pixel blocks so compression cannot mix adjacent cells. Raw RGBA8 needs no block alignment. Invalid layouts fail before creating output.

This prevents offline cross-cell filter contamination; it does not repair an already blurred master, discover cells, or guarantee arbitrary runtime bilinear/mipmap sampling is atlas-safe. Keep painted atlases on `painted2d`; inspect actual game draws before delivery. BC3 is still lossy, including intermediate alpha values, so palette/alpha equality is a pre-compression guarantee, not a lossless DDS claim. No extra model weights, full-pack copies or automatic global sharpening are used.

Synthetic regression checks: `python -m unittest discover -s tests -p test_author_hd_art_profiles.py -v`.

## Optional palette-edge enlargement

For deliberately pixelated sprites/icons, `--pixel-edges --scale 2 --profile painted2d` applies conservative equality-only corner reconstruction, rather than simply doubling every pixel. It uses only colours already present in the source: two adjoining neighbours must match exactly in **all RGBA channels**, opposite neighbours must differ, and a replacement must have the centre pixel's alpha. Raw coverage therefore stays exactly nearest, with no enlarged transparent silhouette. The outer source-pixel border stays untouched. With `--atlas-regions`, each cell is processed independently under the same guard rules above (and block alignment for BC3).

This is opt-in and limited to 2×; it cannot be combined with `--smooth`, `--nearest` or `--master`. It is intended for discrete pixel-art contours, not a general restoration model for painted gradients. A gradient with no exact neighbour matches remains nearest. It can reshape opaque internal colour corners, so review the preview before using it on line art. An explicit `--alpha-mask` still overrides coverage deliberately. BC3 compression remains lossy afterwards; RGBA8 preserves the resulting pixels exactly. The sidecar remains the same content-bound `painted2d` runtime contract.
