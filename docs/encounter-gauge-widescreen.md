# Field encounter gauge in 16:9

The retained field capture (`at1-field-draw-fe136b6f4f7647ba9daf62ce8fd4e96b/kept/out/field-draws.json`, reported frame 9150) identifies draws **614–616** as three `AT_ENCOUNT.tm2` sprites. The backing, blue fill and frame are authored as separate draws. At the same 1440-pixel fitted height, the visible blue fill measured **384 px** in 4:3 and **512 px** in uncorrected 16:9; its height did not change. Those are colored-pixel bounds, not the entire sprite rectangle.

The exact JP retail caller starts at `1CAD24` and calls `119060` from `1CAE50`. The original `1163B0 → 116588 → 118B58 → 114A28 → 1147E8` type-0 route selects the `42D470 → 415C4C`, `42D4A0 → 415C60`, and `42D4D0 → 415C38` descriptor/sprite pairs in that order. The existing `1149AC`/`114A00` final XYZ hooks check those pairs, index/type zero and the saved caller chain (including return `1CAE58`). The native fill still adjusts its own U, width and X as the gauge changes. Other uses of the atlas are not selected.

For each recognized vertex, the wide packet uses `X' = 640 − (640 − X) × 3/4` in the guest 640-wide coordinate domain. Anchoring at the viewport edge preserves both physical width and physical right inset when the final blit expands X by 4/3. No UV, Y, Z, RGBA, drawing order, texture or layout/animation state changes. Classic 4:3 and movie frames keep original packets.

| Full-gauge quad | Original guest X | Corrected wide guest X | Classic 1920×1440 X | Old wide 2560×1440 X | Corrected 2560×1440 X |
|---|---:|---:|---:|---:|---:|
| Black backing / blue fill | 457–587 | 502.75–600.25 | 1371–1761 | 1828–2348 | 2011–2401 |
| Frame | 436–640 | 487–640 | 1308–1920 | 1744–2560 | 1948–2560 |

X values are viewport-local geometric edges, not a rasterized-pixel claim. Full backing/fill are 390 physical pixels wide with a 159-pixel right inset in both corrected wide and classic. Frame width is 612 physical pixels and its right edge remains flush. Guest Y stays `399–413` for backing/fill and `334–448` for the frame.

## Actual Windows drawable

At frame 8000 on Windows DX12, `ffd23bc` used the same component install and QA card as `25e4b47`, with a 2560×1440 drawable and 100% render scale. At output Y=1302 the contiguous blue span (B−G>68 and B−R>55) measured 375 px in classic, 500 px in old wide, and 372 px in corrected wide. Its inset from the active viewport edge was respectively 159, 212, and 160 px. The 3 px residual exceeds the initial 2 px pixel-width tolerance; these thresholded artwork edges are not identical across the two aspect resolves even though packet geometry agrees. Across Y=1286…1324 sampled every other row, the maximum width and inset differences between classic and corrected wide were 3 px and 2 px. The entire classic GS image was unchanged; changes between the two wide drawables were confined to the lower-right HUD, `[1744,2556) × [1080,1440)`.

## Moving field and audio control

In the Windows `ffd23bc` PLAYER, the same isolated card and D-pad route (right/down/left/up/right after frame 8000) were replayed at 2560×1440 and 100% render scale. Actual presented frames 8000 and 8150 showed the blue fill; frames 8390 and 8620 showed turquoise/green as the actor and camera moved. On scanline 1302 the visible spans were 375/372 px (classic/wide) in the blue phase and 378/376 px in the turquoise and green phases. The measured right insets remained 159/160 px throughout. These are colour boundaries within the artwork, not a measurement of fill percentage. Both modes hid the gauge for Lyner’s dialogue at frame 9000. Neither run wrote to the memory card.

In a matched single-thread 16:9 playback with the same simulated audio device, five synchronous final-drawable screenshots coincided with five queue underruns (2.12 s of padding). With GPU readbacks disabled and identical input, PCM capture remained enabled: 150.08 s of stereo PCM16 at 48 kHz reached the callback, with zero underruns or dropped samples. The final 10 s had zero samples at either PCM rail, no digital-silence runs of 10 ms, and RMS −30.27/−31.40 dBFS left/right. This is bounded playback verification, not a physical-speaker or campaign-wide quality result. Do not use synchronous screenshot timings as steady-state audio benchmarks.

## Headless regression

Run `python -m pytest tests/test_encounter_gauge_widescreen.py` with `AT1_ELF` set to the exact `SLPS_256.04` and `AT1_WIDE_GENERATED` set to the pinned retail text-stage AOT (`retail-2f0a3fe2-text-ascii`). Use the workspace `agent-storage` runner for compiler and pytest output. The test runs the production widescreen instrumentation's composition stage and the retail gauge update/color/layout/packet routines under ASan and UBSan. It seeds the already-uploaded texture state and stops before GS execution. It verifies full, partial, minimum and empty fills, exact X change, byte-identical non-X data, and refusal for no active frame, movie, wrong caller, a copied list and a mismatched descriptor/sprite pair. Compiling the same fixture with `3b569caf` fails at `missing right-anchored gauge XYZ`. No post-fix game capture is required by or produced by this test.
