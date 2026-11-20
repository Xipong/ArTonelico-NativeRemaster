# Retail title background strip witness

The title background has a source-backed reproduction separate from the
framebuffer feedback tests. Its transition path draws **14 ordinary direct-color
texture sprites, each 640 × 32 logical pixels**, covering 640 × 448. They are not
framebuffer-feedback sprites. The backdrop's strip interval matches the reported
horizontal artifact spacing; the actual game frame was not available to validate
the association end to end.

## Reproduce from the original executable

```sh
python tools/inspect_title_strip_sources.py --elf game-data/boot.elf
AT1_ELF=game-data/boot.elf python -m pytest -q tests/test_title_strip_sources.py
```

The tool accepts only the pinned SLPS-25604 executable with SHA-256
`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.
It checks the file-backed ELF segment, executes the actual descriptor initializer
at `0x00133F4C..0x00134024`, and traps unselected instructions, input reads, output
writes, and control flow. This tiny bounded executor covers only this leaf slice;
it does not run the game. The report contains metadata, not game pixels or
executable bytes. The test also executes the initializer with a nonzero integer
position offset and checks that it translates XY without changing UV.

The checked report is [title-strip-source-witness.json](title-strip-source-witness.json).
It records exact instruction-span hashes and actual JAL callsites, including:

| Source address | Role |
| --- | --- |
| `0x002D3504` → `0x002D3464` | Title draws its backdrop before foreground objects. |
| `0x002D3464` → `0x00134C34` → `0x001345E8` | Backdrop animation and strip draw. |
| `0x00133D20` → `0x00134D6C` | Two sets of 14 upload packets; source advances 61,440 bytes per strip. |
| `0x00133E94` | Material 1: PSMCT24, authored width 640, height 32. |
| `0x00133B5C` | Lazily reserves 320 GS blocks for the shared strip texture. |
| `0x00133F4C` → `0x00134024` | Real descriptor loop, 96-byte stride at `0x00C3EE40`. |
| `0x00111844` | Ordinary texture sprite packet writer. |

Each upload targets the same base pointer from runtime global `0x0058E05C`, also
used by the material's TEX0. TEX0 has TBW 10, TW 10, TH 5: the addressable texture
extent is 1024 × 32, while each upload writes 640 × 32. The original draw loop
replaces this texture's contents before drawing each destination strip. At
neutral color, full opacity and zero position offset, a separate fast branch can
transfer the whole backdrop directly.

The allocation at `0x00133B5C` requests 320 256-byte GS blocks: exactly 10 pages
for 640 × 32 CT24/CT32 storage. The nominal TEX0 extent spans 16 pages. Ownership
checks over that unused tail can therefore include unrelated render-target
storage and unnecessarily reject the native scene. Proving the actually sampled
10-page footprint fixes that admission problem without treating neighboring
rendered memory as static art.

## Why this matters to native sampling

With the original GS XYOFFSET removed, descriptor `i` is exactly
`(0, 32*i)..(640, 32*(i+1))`. Adjacent geometry edges meet; this producer does not
have a fractional gap. Every strip uses UV `(0.5, 0.5)..(640.5, 32.5)`.

The canonical compute renderer's near-unit direct-texture path samples the
original covered logical pixels. A 32-row strip therefore samples V `0.5..31.5`.
The native continuous path can evaluate, for example, local Y `31.75` as V
`32.25`. Point sampling with repeat then addresses row 0; linear filtering can
mix the final row with row 0. Horizontally, sampling beyond the authored 640
columns can reach unuploaded texture storage even though TEX0 allows 1024 columns.
Primitive-local sample bounds address this tail without reducing output
resolution or snapping the continuous geometry of unrelated sprites.

The witness does **not** establish the live inherited CLAMP or TEX1 values. The
generic sprite packet writer emits TEX0 and XY/UV but does not set those sampler
registers in this slice. Regression rendering must therefore exercise relevant
point/linear and repeat/clamp cases explicitly. This source audit also does not
measure game FPS or prove the user's exact runtime draw sequence; those require
the complete local game resources and a captured run.
