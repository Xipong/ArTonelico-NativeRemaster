# Native final-present capture

Use this diagnostic to measure the geometry the native WGPU presenter actually
submitted. `--frames-dir` and the closing `PS2_NATIVE_SNAPSHOT` (`native-last.ppm`
in the probe) read the **GS display buffer**: a QHD case can return 2560×1792
there even when the drawable is 2560×1440. They are not screenshots of the final
viewport or settings overlay.

## Capture a scene

In an owned run, pass `--native-window --resolution 2560x1440 --present-at 1200
--present-at 2400` to `tools/probe_native.py`, together with the runner, game
data, stop frame and any scripted input for the scenario. Pick frame numbers
where the desired scene or game menu is already displayed. The probe uses its
existing private Win32 desktop without switching the input desktop. Its
`probe-evidence.zip` carries the exact `frames/present_*.ppm` under the
`present_capture` receipt field, separate from the raw closing capture. A
missing or malformed requested drawable fails the probe, even if the raw
capture succeeds.

For a direct `ps2run --window` launch (including a Windows runner under
Proton), give its process an existing QA directory in `PS2_PRESENT_CAPTURE_DIR`
and 1–64 positive decimal source frames in `PS2_PRESENT_CAPTURE_FRAMES`, e.g.
`1200,2400`. Set these in the private-launch JSON `environment` for a custom
Windows QA run. The public launcher strips inherited `PS2_*` overrides by
design; these environment variables are for direct runner/QA launches. No
player setting changes. An older runner without this feature cannot supply
final-present evidence.

`present_01200.ppm` is a P6 RGB file, created exclusively to avoid overwriting
existing evidence. Its comment records `source_frame`, `gs=widthxheight`,
`viewport=x,y,width,height`, and `blit_flags`. Its image size comes from the
acquired WGPU texture, not the requested resolution. The copy is encoded after
the production blit and host overlay draw, from the **same** swap-chain image
passed to `wgpuSurfacePresent`. Only successful native present calls publish
pixels. The copy removes row padding and alpha and writes the correct RGB
channel order, without crop, resize, or affine changes. It shows the bars,
postfilter and app overlay (when drawn), not OS decorations, pointer, compositor
effects or physical scanout.

Capture does not force a present. If the exact source is superseded, capped,
or never becomes presentable, there may be no file. A repeated present of the
same successfully captured source does not rewrite it. Requests require a
native surface offering `CopySrc` and a supported 8-bit RGBA/BGRA format. An
unsupported surface logs a refusal instead of exporting raw GS pixels under
the new name. With capture unset, swap-chain usage is unchanged and no
readback buffer, copy, map, wait or file I/O is added. Selected captures can
stall the presenting owner and are not timing benchmarks.

## No-game verification

From this checkout, using the shared Windows WGPU and compiler:

```sh
/home/xipong/agent-work-main/scripts/agent-storage run --task at-present-dx12 \
  --keep out/present-capture.json --keep out/present-capture-dx12-qhd.png -- \
  /home/xipong/agent-work-main/scripts/agent-python -B tests/run_present_capture_wgpu.py --backend dx12
```

The synthetic private-desktop DX12 probe uses the production blit WGSL and
capture path. It compares every pixel at 2560×1440 and at unaligned 641×360
against the expected 4:3 viewport, black bars and an overlay marker drawn in
a bar. It checks rejection, deduplication and refusal to overwrite. Vulkan did
not expose a surface-compatible adapter on the tested Windows non-input
desktop; the test does not establish Vulkan/Proton or live gameplay acceptance.
