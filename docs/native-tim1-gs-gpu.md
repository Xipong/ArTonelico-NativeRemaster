# Offscreen TIM1 compute-painter acceptance

This opt-in test advances `native-tim1-gs-cpu.md` through the actual production
`gpu.cpp` upload, CLUT, raster and readback pipeline using the complete `gs.wgsl`.
The CPU rasterizer is disabled by asserting `gpu::Mode::primary`. Results are
checked only after GPU readback into host memory. It does not use the separate
native-UI drawing route or replace the production transfer/painter implementation.

Five authenticated private B01 TIM atlases pass the following checks:

- actual GIF walker and packed register/image handling, under three transfer
  chunk sizes, followed by every indexed texel and CLUT entry readback;
- unchanged VRAM sentinels outside the deliberately reserved upload regions;
- every RGBA pixel of a 1:1 textured sprite, under explicit test-only nearest/decal
  TEX0/TEXA state, against the file palette's RGB555/STP oracle;
- changed TEXA alpha must alter output exactly; restoring it restores all pixels;
- a separate zero CLUT must produce zero output, and rebinding the original CLUT
  restores the baseline (guards against stale palette/decoded-texture state);
- disabled TRXDIR must not accept a poison payload or alter any of the 4 MiB VRAM snapshot.

## Backend and scope

The recorded local run used **OpenGL llvmpipe**, a software adapter. It exercises
the GPU API and compute shader path, not physical GPU speed. The fixture logs
the linked wgpu-native version and production adapter/device diagnostics. Vulkan was unavailable
in that environment. Production backend selection remains unchanged. The explicit
`AT1_TIM1_GPU_TEST_BACKEND=opengl` setting builds a test translation unit that maps
the one default `WGPUInstanceBackend_Primary` mask to GL. It refuses this seam if
that source occurrence is no longer unique. Omitting the setting uses the normal
production routing. There is no silent backend substitution or CPU fallback pass.

The fixed sampler state is a test setup, not the original game's recovered render
state. No surface/present, live gameplay, actor/camera identity, ACK ownership or
high-refresh interpolation is proven. Assets and images remain private; no image
files are emitted. The fixture has explicit rejecting scheduler, queue, native-UI
and presentation boundaries. Experimental hardware drawing is off; its unused
shader symbols contain deliberately invalid sentinels, so reaching that optional
route cannot silently act as acceptance. The tested compute painter receives the
complete checked-out production shaders. Diagnostic thread registration is inert.

## Running

Provide `AT1_ELF`, `AT1_ANIMATION_PAK`, `AT1_WGPU_INCLUDE` (directory containing
`webgpu/wgpu.h` and `webgpu/webgpu.h`) and `AT1_WGPU_LIBRARY` (the matching native
shared library). Missing explicit inputs skip; once configured, adapter/pipeline
failure is a test failure. Run `tests/test_tim1_gs_gpu.py` with pytest. The current
runner is a Linux GCC/AVX2 targeted harness, not a full game build. Shader/driver
validation and exact readback are checked here; host ASan/UBSan coverage is supplied
by the separate CPU/source-parity tests, not claimed for this GPU-library run.
