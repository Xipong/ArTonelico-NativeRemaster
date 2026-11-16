> Safety update: direct native submission is currently disabled. Omitting the
> queued prompt packet changes the later original DMA/packet-bank lifecycle.
> Input-device keycaps remain available through the existing explicit-PRIM
> REGLIST packet fallback. The Canvas encoder and GS retirement tests below
> validate those components, not admission through the disabled direct branch.
>
> The gate regression passes ASan/UBSan: 30 source/device cases, 1,568 checks,
> zero native submissions with an accepting sink; fallback bytes/CPU/count and
> capacity-flush resume match. The independent GS retirement fixture still passes.

# Source-bound shop/equipment prompt canvas

The six existing authenticated input-prompt identities now have an optional
native render consumer: help/settings, shop buy/sell and equipment confirm/back.
No new source identities, controller mappings, battle labels or font substitutions
are introduced. The original measurement, layout, control counts and continuation
at `0x13342c` remain with the existing game code.

## Admission and fallback

At an **already empty** guest packet context, the hook builds a small white-ink
canvas from the existing keycap/controller geometry and uses the ordered native
renderer. Nonempty contexts keep the packet path; no artificial guest flush or
new yield/pending-state lifetime is introduced. A normal capacity-triggered flush
can resume into the direct path. This is a limited consumer, not a claim that
every prompt frame bypasses GIF. `counters().native_draws` records accepted draws.

The canvas matches the current untextured sprite raster's ceil(start)..ceil(end)-1
logical-pixel coverage, including fractional fixed16 coordinates and upscale.
The bridge requires the original /128 source-over blend, no ATE/DATE/PABE/FBA,
no depth writes and either disabled or always-pass Z testing. Existing target,
frame-mask, scissor, XYOFFSET and render-lane guards also apply. A missing sink,
unmatched state, tracing or refused submission retains the packet route.
Alpha0 specifically stays on that route: an original transparent sprite can still
write CT32 alpha, whereas a generic transparent canvas is a no-op.

## Correct packet fallback and GS poststate

The previous emitter put PRE/PRIM into a **REGLIST** tag. The actual GIF parser
applies PRE only to PACKED tags. Thus that old packet could retain a previous
textured primitive even though its comment called it an untextured sprite.
The fallback now writes PRIM explicitly using `PRIM/RGBAQ/XYZ2/XYZ2` in each
REGLIST loop (`0x5510`). The regression executes the actual parser and demonstrates
that the old PRE tag does not change PRIM.

Successful native rendering also retires the omitted packet's functional GS
poststate. On the render owner, the real PRIM/RGBAQ writers and two non-drawing
XYZ3 writes reproduce the last vertex pair, count reset and attributes. Q resets
to1 as at a real tag boundary. GS register-write, setup-generation and primitive
counters account for all source spans. No second rasterization is performed.
Tracing refuses the direct path rather than synthesizing a misleading trace.
GIF tag/path diagnostics naturally differ because no GIF packet was submitted;
this is not an assertion that every diagnostic counter is byte-identical.

## Checks and remaining gates

`test_native_prompt_canvas.py` verifies the original retail ELF digest before
loading its actual PT_LOAD segments. The component fixture exercises production
source/scope admission, 30 source/device/token cases, pixels versus decoded fallback
packets, source packet retention, natural flush/resume, alpha0 and state refusals.
Its flush callback and native sink are controlled, not a live AOT scheduler.

A separate differential fixture compiles the actual GIF walk/tag/reglist and GS
write/vertex/kick bodies. Across spans1–352 and four prior vertex counts it compares
all GS State bytes and the above GS counters with native retirement. The actual
render-owner function is also executed with controlled GPU acceptance/refusal and
trace gates. ASan/UBSan pass; leak detection is disabled for the ptrace executor.

Captured production-hook canvases pass 1,440 complete production WGSL offscreen
readbacks: dense/sparse transport, CT32/CT24, clipping and scales1–6, zero pixel/API
errors. The existing 1,080-case dense/sparse/atlas gate and negative controls also
pass. Backend: Mesa llvmpipe OpenGL. No Windows/full-runtime build, complete AOT
campaign, live game screenshot, input-device run or FPS claim is made here.
Existing host-owned prompt scope/overflow state is not converted into a new
savestate protocol; this slice adds no new suspension point.

```sh
AT1_PROMPT_ELF=/path/to/boot.elf AT1_UI_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 \
  python3 -m pytest -q tests/test_native_prompt_canvas.py
# Supply AGENT_OBJ_DIR/AGENT_OUT_DIR through the normal test workspace wrapper.
python3 tests/run_native_ui_linux.py --work-dir /tmp/prompt-readback \
  --backend opengl --prompt-canvases "$AGENT_OUT_DIR/prompt-canvases.bin"
```
