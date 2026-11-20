# Native final-present capture

Use this diagnostic to measure the geometry the native WGPU presenter actually
submitted. `--frames-dir` and the closing `PS2_NATIVE_SNAPSHOT` (`native-last.ppm`
in the probe) read the **GS display buffer**: a QHD case can return 2560×1792
there even when the drawable is 2560×1440. They are not screenshots of the final
viewport or settings overlay.

## Capture a scene

In an owned run, pass `--width 2560 --height 1440 --present-frame 1200
--present-frame 2400 --frames 2500` to `tools/probe_portable.py` against the
embedded native player. Use `--press` for scripted input, and pick frame
numbers where the desired menu or scene is already displayed. The probe runs
on its private Win32 desktop without switching the input desktop.
`public-probe.zip` contains the lossless `present_*.png` images and a
`presented_frames` receipt with the source token, GS extent, viewport and
drawable size. A missing or malformed requested drawable fails this capture
leg; other valid requested frames remain in the archive.

For timing, run the same scenario separately with `--frame-timing` instead of
`--present-frame`. It records logged source refresh intervals from refresh 2
onward and the completed-present summary, with no screenshot readback. Neither
metric measures physical scanout. A recorded QA card can be copied into the
isolated run with `--qa-card-evidence`; never point a test at active saves.
Use `--hitch-ms 50` with `--frame-timing` only in a separate diagnostic leg to
log long steps such as a swapchain acquire, event pump, or slow refresh. This
adds observers to the run, so keep the clean timing log as the benchmark.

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

In the normal threaded player, a requested source retains its immutable display
fields until its next ordinary presentation deadline. The render queue yields
before consuming later GIF/UI/display work; the host keeps polling events and
waits in slices of at most 4 ms. The capture does not bypass the FPS cap, run an
extra game tick, or substitute a later picture with the requested filename.
This explicit diagnostic hold can add backpressure to the source and belongs
in the capture leg, never a performance benchmark.

Between native attempts, a two-second deadline bounds the source hold; it does
not interrupt an in-progress driver or readback call.
A failed acquire/present may retry the same retained pixels before that deadline;
its original input ACK remains retired and the retry carries no new ACK. Hiding
the window, resetting the source, an unavailable drawable, or expiration cancels
the current capture with a logged reason. Ordinary GS reset preserves requests
for future source frames; an observed source-clock rewind cancels old-timeline
requests. Shutdown fences the VU outbox and drains already queued sources and
captures before tearing down the presenter, including the last requested frame
without `--snapshot`. It never waits for frame numbers the source did not produce.

The non-threaded source-bound routes retain their existing cap behavior and may
still supersede a requested source. Missing, unsupported or cancelled requests
are retired, so they cannot leave the one-submission diagnostic budget active
for the rest of the run. A repeated present of the same successfully captured
source does not rewrite it. Requests require a
native surface offering `CopySrc` and a supported 8-bit RGBA/BGRA format. An
unsupported surface logs a refusal instead of exporting raw GS pixels under
the new name. With capture unset, swap-chain usage is unchanged and no
readback buffer, copy, map, wait or file I/O is added. Selected captures can
stall the presenting owner and are not timing benchmarks.

## Historical no-game verification

Earlier baseline, using the shared Windows WGPU and compiler:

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

This Windows probe predates the PR17 follow-up and was not rerun for its source
hold, cancellation or shutdown changes. Those changes were checked with the
portable production-owner, host and capture lifecycle fixtures described in
[presentation timing](presentation-timing.md).
