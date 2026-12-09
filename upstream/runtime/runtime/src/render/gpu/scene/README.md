# Native scene backend

`../hwdraw.hpp` is the renderer-facing API. `../hwdraw.cpp` owns initialization,
reset, publication and retirement. The files here are private implementation
units; they do not depend on textual inclusion of another `.cpp`.

| Responsibility | Implementation |
|---|---|
| Raster classification, material programs and device preparation | `raster.cpp`, `initialization.cpp` |
| Color/depth ownership, snapshots and checkpoint surfaces | `surfaces.cpp` |
| Source World and Screen intake | `world_source.cpp`, `screen_source.cpp` |
| Canvas, party HUD, dialogue and portraits | `canvas.cpp`, `dialogue.cpp` |
| Motion prefixes and visual publication | `motion.cpp` |
| Material bindings and UV residency | `bindings.cpp` |
| World material proofs and native draw recording | `world_material.cpp`, `world_draw.cpp` |
| Retained history, sampling and command recording | `visual_history.cpp`, `visual_sampling.cpp`, `visual_record.cpp` |
| Ordered source command recording | `source_record.cpp` |
| Shared cache lifetime and diagnostics | `state.cpp`, `diagnostics.cpp` |

Private headers describe raster, world, retained-scene, surface and recording
types. They keep the existing ownership contracts. Namespace-scope caches are
defined once in `state.cpp`, in their original initialization order. Function-local caches retain their lazy initialization.
Fixtures that inspect those internals include `internal.hpp` and link the same
production translation units as PLAYER.
