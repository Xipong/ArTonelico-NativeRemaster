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
| History, sampling and shared raster program execution | `visual_history.cpp`, `visual_sampling.cpp`, `visual_record.cpp` |
| Ordered source resource events and program admission | `source_record.cpp` |
| Shared cache lifetime and diagnostics | `state.cpp`, `diagnostics.cpp` |

Private headers describe raster, world, retained-scene, surface and recording
types. `native_targets` owns every color bank and its draw/depth proof; `SC.writer`
selects that same owner. Retaining or resuming a writer never transfers its
generation or copies bank metadata. The generation supplies its viewport and
formats, while the selected picture owns publication metadata. Portrait and
party groups derive their role from the color identity. Namespace-scope caches are
defined once in `state.cpp`, in their original initialization order. Function-local caches retain their lazy initialization.
Fixtures that inspect those internals include `internal.hpp` and link the same
production translation units as PLAYER.

World admission retains immutable native and replacement image selections and
CPU material words. Material classification and retained-output proofs prepare
opacity metadata without a sampled GPU image. The recording path admits that
image and the setup range when it binds a raster consumer. A certified repeat
program using a constant RGBA value reads the packed value from setup instead;
another program can still promote the same retained pixels to an image later.
Replacement and source retirement preserve every earlier selection until its
last scene and submitted GPU reader release it.

Source raster groups and retained scenes execute the same `OwnedScene` actions.
The ordered source lends its sealed vertex/setup upload and reuses an encoding
scope's descriptor cache and preparation workspace. A retained scene owns its
immutable operands and history key. Destination snapshots, Field planning,
depth comparison, material binding and draw joining have one executor; source
resource events and visual-time sampling retain their distinct ordering rules.

Deferred color belongs to its Gen; shared depth owns its latest immutable
pending recipe independently. A matching color image can be restored while Z
remains pending. A superseded color consumes its own clear/seed using private
Z; a late depth reader after color replacement uses private RGBA. A dirty color
hint lets a real tuple consumer complete both planes in one replay. Retaining
a surface lease does not request its rasterization. Full clears and resize
transfers consume only the planes whose previous contents they actually read.

OwnedScene::Execution owns one numerical observation across paint probes,
prefix selection and final recording. It retains only the World prefix already
observed by a probe, then consumes the remaining actions through one temporary
value. A new output decision always observes live channels again.
