# Target resolution and native raster detail

The primary GPU renderer is not a 640x448 bitmap enlarged by the window. It
rasterizes geometry into `SCALE x SCALE` samples for each compatibility pixel.
Those samples survive the display extraction. With a 640x448 game frame:

| Profile | Internal sample grid | Display viewport |
| --- | --- | --- |
| desktop-qhd (6x) | 3840x2688 | 2560x1440 |
| desktop-4k (6x) | 3840x2688 | 3840x2160 |

The existing source-bound Hor+ camera projection remains unchanged. Native UI,
original low-resolution art and render-target effects retain their own existing
paths; more raster samples do not invent higher-resolution source textures.
This is still the GS-compatible sample-storage ABI, **not** an independent
2560x1440/3840x2160 scene framebuffer or a claim of full native scene ownership.

## Exact target-area resolve

For ordinary downsampling (both axes at least 1:1, at most 8:1), presentation now
integrates each source sample's exact area covered by the destination pixel.
The old path averaged several bilinear reconstructions. That filtered the image
twice and, particularly at UHD, softened X even though source and destination
both had 3840 columns. The new path leaves the 1:1 axis intact and resolves only
the necessary coverage on the reduced axis. It uses the same immutable current
and previous field buffers, preserves existing field blend behavior, and does
not change camera, aspect ratio, viewport placement or frame timing.

Tiny windows exceeding 8:1 reduction and mixed enlargement/reduction retain the
previous bounded reconstruction. Upscaling, sharp/soft presentation options and
edge-AA selection are unchanged outside the reduction branch. This is an
image-quality repair in the actual target-resolution resolve, not a new scene
interpolator, geometry replay path or full-game visual acceptance.

## Regression witness

Run `python tests/run_native_blit_linux.py --out /tmp/native-blit` with wgpu-py
and NumPy installed. The test runs the production vertex/fragment entry points
offscreen at QHD and UHD with field blending on/off, comparing GPU readback to
an independent rational-area CPU oracle. It also covers 8:1, odd dimensions,
scissor, unity-X detail, and unchanged extreme/mixed-axis fallback. An optional
`--names DIR` uses private battle-name captures; no game assets are bundled.
The old bilinear path is a negative control obtained by removing only the new
area branch. This verifies resolve mathematics, not live gameplay or GPU timing.
