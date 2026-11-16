# Isolated GS command replay foundation

Status: **test-only foundation, not working animation interpolation**. The game
presentation and simulation are unchanged. No player-facing option is enabled.

`runtime/src/gs/gpu/isolated_replay.hpp` reruns owned compute submissions against
private copies of all six persistent GS shader resources: VRAM, swizzle tables,
CLUT, scratch, upload cache and decoded texture cache. Parameter and arena buffers
are recreated from owned submission data. Live resources are only copy sources
at initialization and are not retained by the helper. Every replay resets all
six private buffers to the immutable initial snapshot.

Upload-cache versions are part of each submission. Transfers are ordered inside
the command encoder before the matching draw. Queue writes to a shared cache
would incorrectly expose the last version to earlier submissions. The helper
uses independent upload buffers instead. Capture limits reject oversized or
invalid command streams before submission. It does not call EE, VU, gameplay,
audio, input, or a presentation callback.

## Evidence

Run from a full checkout with a C++20 compiler, Linux Python `wgpu` (tested 0.33.0)
and a working OpenGL/Vulkan adapter:

```
python tests/run_isolated_replay_linux.py --work-dir out/replay --backend opengl
```

The offscreen test uses a probe touching all mutable bindings and reading all
read-only bindings, two different cache versions, poisoned original resources,
repeated execution and invalid-input refusal. It also runs the complete
production `gs.wgsl` native UI entry point against private VRAM and checks its
pixel plus unchanged live VRAM. Tested on Mesa llvmpipe/OpenGL. The runner records
source hashes, adapter output and pass/fail in `isolated-replay.json`.

## Not yet proven

This is not full-game scene capture or higher-Hz motion. Current production
benchmark code replays into shared resources and must not be repurposed for
interpolated presentation. Connecting this helper needs fail-closed lifecycle,
resource-version and side-channel guards, bounded capture and real-game parity.
The existing actor observer does not establish complete camera, background or
slot-0 draw coverage, stable object generations, or interpolation semantics.
Repeating these commands would redraw the same poses, not create animation.

Full game assets were not present in this test environment. No Windows gameplay,
real scene parity, QHD/4K motion or audio synchronization acceptance is claimed.
