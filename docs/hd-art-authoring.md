# HD texture authoring

Use `tools/author_hd_art.py` from the SOURCE tree to make a standalone DDS pack for the native game. The tool runs offline with Python 3.10+, Pillow with DXT5 writing support (verified with 12.3), and NumPy. An existing keyed DDS is the quickest starting point. A named original requires a PCSX2-compatible native key witness.

## Starting from an existing replacement

Run these commands from SOURCE. Put each output under an existing parent directory.

```bash
python tools/author_hd_art.py export --dds "/path/to/original-key.dds" --output /path/to/texture-input
python tools/author_hd_art.py build --dds "/path/to/original-key.dds" --scale 2 --output /path/to/artist-pack
```

The export includes an RGB PNG for editing, a grayscale raw GS alpha mask, a display preview, and a receipt. The build upscales the RGB with Lanczos by default. Use `--nearest` for texture atlases that should preserve hard pixel boundaries. The build also accepts `--master /path/to/edited-rgb.png` for an image from an editor or local upscaler. For example, run a 4× Real-ESRGAN model on `source-rgb.png` and use the output PNG with `--scale 4 --master`. Keep the exact canvas and atlas coordinates throughout.

The master supplies RGB. The build uses the source alpha at the new resolution with nearest-neighbor sampling so signed-off silhouettes and raw GS coverage are retained before BC3 compression. To edit transparency, pass `--alpha-mask /path/to/alpha.png` with an 8-bit grayscale PNG at the final size. Store raw GS values in this mask. A texture with source opaque alpha 128 should normally keep 128 in the authored mask. `replacement-preview.png` maps that alpha for ordinary image viewers. DDS compression is lossy and the game applies its usual texture and blending rules.

## Starting from a named original

Generate the extracted catalog and then a key witness. The extractor accepts the local SLPS-25604 ELF and installed `game-data/assets/RPK.BIN`. Use a fresh catalog directory and a witness path outside it. The witness command uses a C++20 compiler on Linux/WSL and the vendored WebGPU headers. You can pass `--cxx` and `--wgpu-include` to use local alternatives.

```bash
python tools/extract_texture_localization.py --elf /path/to/boot.elf \
  --rpk /path/to/game-data/assets/RPK.BIN --pattern 'AT_RING_MOJI[.]tm2[.]lzr$' \
  --output /path/to/extracted-art
asset=res/TIM/battle/AT_RING_MOJI.tm2.lzr
python tools/author_hd_art.py witness --catalog /path/to/extracted-art/catalog.json \
  --asset "$asset" --output /path/to/witness.json
python tools/author_hd_art.py build --catalog /path/to/extracted-art/catalog.json \
  --asset "$asset" --witness /path/to/witness.json --scale 4 --output /path/to/artist-pack
```

Use `export` with those same catalog, asset and witness arguments to obtain PNGs before making a master. An unambiguous catalog ID such as `r2355-m15` also works. The tool verifies the TIM2 digest against both the catalog and the witness. The CPU probe recreates a full-level indexed upload and its original palette. Actual game draws can use a different region, palette, pixel storage mode, or mip state. Check the target scene before treating an authored replacement as active there.

## Play and inspect

```powershell
.\ArTonelicoLauncher.exe --textures "C:\path\to\artist-pack"
```

A restart rebuilds the replacement index. The output uses `replacements/<normalized-key>.dds` with one legacy BC3 level. Its receipt records the source, key, output dimensions, and SHA-256 digests. The selected custom directory supplies the optional user HD lane for that launch. Localized artwork takes precedence on matching texture keys in Russian mode. Use a separate pack directory with one DDS per normalized key if combining multiple authored textures.

A private Real-ESRGAN run used the installed NCNN Vulkan binary with `realesrgan-x4plus-anime` on the RX 6800 XT. It processed the 128×256 original battle command atlas and emitted a 512×1024 BC3 DDS. The native CPU consumer indexed and loaded the DDS from the user HD directory at the original game's fixture key. Native texel readback confirmed raw alpha endpoints of 0 and 128. This check covered the source upload and DDS intake on the CPU. A live draw using the created atlas remains to be verified.
