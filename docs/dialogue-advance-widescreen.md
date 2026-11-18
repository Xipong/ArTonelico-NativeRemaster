# Dialogue advance prompt in 16:9

The magenta chevron and diamond at the lower right are **one animated quad**, separate from the balloon, field interaction marker, and encounter gauge. In the original matched 2560×1440 drawable captures at source frame 9000, the color mask measured:

| Mode | Magenta rectangle (X, Y; width × height) | Active right inset |
|---|---:|---:|
| Classic 4:3 (viewport `320,0,1920,1440`) | `2078,1238; 72×115` | 90 px |
| Old 16:9 (viewport `0,0,2560,1440`) | `2344,1238; 96×115` | 120 px |

A private replay of the same `ffd23bc` Windows player and disposable card reproduced the old wide frame **byte-for-byte** (`9000.png` SHA-256 `bba975ff18e6cf40b1c29200b3c08b93ea9aedad30fb8d0cd498e0b7cee32aa5`). Retained draw trace: `at1-advance-wide-trace-123d15e8e9294a34b23c4b5229909133/kept/out/draws.zip` under workspace `logs/agent-runs`. At render frame 9000, primitive 516 is a sprite with TEX0 `0x20958905de408900`, UV `(1544,8)–(2056,632)` and guest rectangle `[582,614) × [385,424)`. The retail type-30 animation phase 3 emits the same XYZ, UV, PRIM and RGBA in the packet fixture.

A second private replay produced a byte-identical draw trace with a watch on `C40506`. The source-frame-9000 latch is set before the draw and cleared on return at `13E940`; its adjacent visibility byte is `1`. This pins the dialogue caller independently of the sprite contents. See `latch-watch.txt` in `at1-advance-caller-ab71d526bf1c4bc9a12c7453c051b4b0/kept/out/draws.zip`.

## Producer and corrected geometry

The exact JP retail route is `13E918` (dialogue draw latch) → call at `13E938` → `1430E0` (advance visible bit) → `119060 → 1163B0 → 116588 → 118250` (type 30) → `114A28 → 1147E8`. Descriptor `417990` selects one of six 20-byte sprite records from `410F90` to `410FF4`. The existing final XYZ hooks `1149AC` and `114A00` now match that descriptor, its selected frame and the saved call chain, including `13E940`. Other callers of `1430E0` are excluded even when they emit the same artwork. The correction is confined to those two X values during live wide composition; no packet format, UV, Y, Z, color, guest state, or visibility/animation update is changed. Classic, movie, and unrelated UI remain outside this new branch.

The wide correction is `X' = 640 − (640 − X) × 3/4` in guest screen coordinates. The pre/post values below come from the actual native GIF packet stores, mapped to the fitted output; they describe the full quad, **not** magenta texels or a post-fix Windows readback.

| Mode | Guest X | Drawable X (half-open) | Full quad width | Active right inset |
|---|---:|---:|---:|---:|
| Classic 4:3 | 582–614 | `[2066,2162)` | 96 px | 78 px |
| Old 16:9 | 582–614 | `[2328,2456)` | 128 px | 104 px |
| Fixed 16:9 | 596.5–620.5 | `[2386,2482)` | 96 px | 78 px |

## Windows drawable acceptance

On `a189f64`, frame 9000 of the matched walk produced a 2560×1440 drawable. The fixed magenta bounds measured `2400,1238; 72×115`, with an 88 px right inset (classic: 90 px). Exactly 9,176 pixels changed from old wide; no pixels changed outside the widget footprints. The disposable memory card was unchanged. Full quad edges above and thresholded artwork bounds are different measurements.

## Reproduction

- Run `python -m pytest tests/test_dialogue_advance_widescreen.py` through `agent-storage`, with `AT1_ELF` set to the exact retail `SLPS_256.04` and `AT1_WIDE_GENERATED` set to the pinned `retail-2f0a3fe2-text-ascii` AOT tree. The fixture executes the authenticated producer through both production packet stores under ASan/UBSan. It checks all six phases, both XYZ endpoints, every other packet byte, visibility and animation state, and rejection of a foreign caller, a copied descriptor, a mismatched atlas, a movie, and an unframed draw. Holding the fixture fixed and linking `8225fd3` fails at `missing right-anchored dialogue advance XYZ`.
- Run `python tests/measure_dialogue_advance.py CLASSIC.zip OLD_WIDE.zip [FIXED_WIDE.zip]` on archives containing the drawable `9000.png`. The original inputs are `at1-walk-classic-a4f9b0d1356c4a15ab389e488135167e` and `at1-walk-wide-pcm-39f33f3669f342e7a96b772892b4f87d`, each at `logs/agent-runs/<run>/kept/out/walk.zip`. An optional matched candidate must match the classic color-mask width, height, Y and right inset to within four pixels and change no drawable pixels outside the padded union of the two widget footprints. The uncorrected wide frame fails this gate when passed as the candidate.
- For a candidate drawable, use the same private walk replay, isolated card, 2560×1440 native renderer at 100% render scale and wide enabled. Request the **presented** source frame 9000 from the candidate player, not the raw GS framebuffer. The matching input sequence is `1800:start:6`, `2700:circle:6`, `3600:start:6`, `4500:circle:6`, `5400:circle:6`, `7300:circle:6`, `8020:right:110`, `8170:down:100`, `8300:left:150`, `8490:up:125`, `8650:right:160`. Confirm the disposable card is unchanged after the run.
