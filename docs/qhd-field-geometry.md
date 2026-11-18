# Field geometry at 2560×1440

Measured on Windows x64 build `2f9575b` (native renderer, RX 6800 XT). Both runs used the same retail component installation, isolated QA card and controller timeline, with a 2560×1440 client and 100% render target. The only launch-setting difference was `--widescreen 0` vs `1`. Both completed 9,150 simulation frames. Readbacks were requested at frames 2200, 3600, 4700, 6800, 8000 and 9150. These are raw GS readbacks, not swapchain captures; dimensions below use the active fitted rectangle reported by the renderer.

At frames 8000 and 9150 the character stands in the same forest clearing. The GS readback was 2560×1792 in both runs. The classic rectangle was 1920×1440 centered in the client; the wide rectangle was 2560×1440. To test whether the background was stretched, fit the readbacks to 480×360 and 640×360 (quarter of the respective active output). Match fixed grayscale background patches by normalized cross-correlation. Positions refer to upper-left coordinates in the active image; Y and the patch size remain fixed.

| Forest detail | Classic → wide X | Y | Patch | Correlation, frame 9150 |
|---|---:|---:|---:|---:|
| Left tree | 64 → 144 | 87 | 48×42 | 0.9997 |
| Upper grass | 250 → 330 | 12 | 50×42 | 0.9997 |
| Right tree | 365 → 445 | 104 | 52×38 | 0.9987 |
| Lower trees | 144 → 224 | 247 | 54×47 | 0.9985 |

This scene reveals 320 output pixels on either side, without scaling the matched features. It does **not** establish correctness of all sprites. On frame 9150 the near-white connected region of the interaction marker (minimum channel >215 and channel spread <28) grows from 136×164 to 178×166 in the fitted images, a visible horizontal distortion. The same threshold on the two adjacent boot highlights does not show comparable horizontal growth.

## Corrected interaction marker

The field-object path `1c74e8 → 1c77ec` owns both layers. The two sprite X stores in the retail packet builder (`12684c`, `126854`) now shrink the offset around the actor’s projected anchor, not around the screen centre. Other callers keep their original coordinates. Single-thread GPU capture now seals the source aspect at each vblank, just like the threaded presenter; previously, a title movie could leave subsequent UI composition disabled during frame dumps.

Repeated the same Windows runs to frame 9150, with zero failed presents. Measurements below are thresholded connected bounds in the fitted images, not sizes of the raw texture:

| Source frame | Classic, before and after | Wide, before | Wide, after |
|---|---:|---:|---:|
| 8000 | 136×163 | 178×164 | 135×163 |
| 9150 | 136×164 | 178×166 | 135×164 |

Both original and new classic GS frames were pixel-identical. In each wide GS frame all changed pixels were confined to the original marker footprint, `[1184,1392) × [824,1056)`; the forest, character outside that footprint, and rest of the HUD were identical. This checks the field marker in this scene, not every field effect or every map.

The [dialogue advance prompt](dialogue-advance-widescreen.md) and [encounter gauge](encounter-gauge-widescreen.md) have separate producers and right-edge alignment tests.
