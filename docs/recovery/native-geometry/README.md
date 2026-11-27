# Interrupted native geometry migration — recovery only

This is a handoff, not a production patch. The previous working tree was lost before push. Source files here were transcribed from complete source listings in the interrupted execution log. They are intentionally outside the active test discovery/build paths. Do not merge as a completed migration; the matching runtime implementation is missing, and these snapshots have not been re-run.

Previous base: 0ded931bf8757d6bf2032a3ccf0c8f41f1e226ed. Recovery branch base: 8b44730668073e6f4fe05e560bddde7a861293ca.

## Recovered contracts

- Common native geometry ABI: `ps2::at1_geometry::Draw`, header fields `prim, tex0, x_scale, flags, count, family`; signed float XY; per-vertex depth, RGBA, UV/STQ and fog. Preserve original material selection, source camera origin and immutable projection snapshot. Shapes fan/strip/sprite decomposition belongs to native consumer. Typed ordered envelope and `Pending` reassemble fragmented payloads, with lifecycle reset and versioned save state handling. No original GIF vertex registers in the envelope.
- Qmap: `at1_qmap_geometry::render(Cpu&, pc, depth, quad)` at 0x15BCB0 and 0x15C33C; continuation 0x15C258. Preserve real callback and bank rotation ordering. The recovered CPU fixture pins source offsets, signed coordinates, frozen aspect at resume, atlas cell metadata and material calls.
- Field: source records / descriptors / field_quad remain source owner. 0x15B730 floor list, 0x15B640 backdrop list, 0x15AAA8 other field list, 0x15B7F8 author. Floor render_field_polygon 0x157960–0x157D28; clip_field_plane 0x15884C–0x158B58. Native source draw uses world|texture_write|source_plane; original texture and palette callbacks must precede consumer. No legacy draw after migration.
- Actor: complete source owner in unit_000A.cpp, replace render bodies and continuation labels, not just visibility. Keep resource callbacks, UV and depth, scheduler debt, save/load, resize stability.
- VFX, HUD, offscreen: same typed producer and renderer contract; preserve ordered reads, materials, alpha, depth, CLUT, native UI placement and pointer inverse. HiP general model path remained incomplete.
- Consumer seam: gs::write_native_geometry(const at1_geometry::Draw&) -> gpu::draw_native_geometry(g_state, draw) -> native viewport clipping and WGPU/HW ordered scene. at1_scene_capture tracks authored/consumed/recorded/submitted/presented. Keep material preparation and actual peripheral synchronization; do not recreate geometry through GS packets. Distinguish the typed transport from legacy geometry commands.
- AOT instrumentation must authenticate original bodies/ELF, preserve inverse composition, register original continuation PCs, edit canonical sources and mirrors. Resource composition in tools/instrument_resource_units.py and build_windows.py NATIVE_TRANSFORMS; do not edit generated units directly.

## Historical test evidence (not a new run)
- Interrupted run reported 768 Qmap retail differential cases and 2112 actor variants. The full harnesses are not recovered here.
- The recovered WGPU fixture exercised controlled native draws for families 0,1,2,3,5,6,7,8 (not HiP), a huge signed-coordinate VFX triangle, and aspect transitions 4:3 -> 16:10 -> 16:9 -> 21:9 -> 4:3. Historical run on Mesa llvmpipe OpenGL backend 7 printed PASS for 384x288, 460x288, 512x288, 672x288, 384x288 with projection scales 1, .833333, .75, .571429, 1. This is pixel readback, not gameplay, present, or perf acceptance.
- No verified Windows PLAYER gameplay, Viola 11062–11065, battle, mouse, save/load acceptance. No claim that current main or the recovered files pass those tests.

## Missing source inventory

New canonical headers: native/at1_geometry.hpp, at1_qmap_geometry.hpp, at1_actor_geometry.hpp, at1_primitive_geometry.hpp, at1_effect_geometry.hpp, at1_hud_geometry.hpp (matching runtime/include mirrors). New runtime/src/gs/gpu/native_viewport_clip.hpp. New instrumenters: tools/instrument_{qmap,actor,primitive,effect,hud}_geometry_units.py. New tests: native_{actor,effect,hud,primitive,qmap}_geometry_cpu.cpp, native_qmap_retail_cpu.cpp, native_field_geometry.cpp, native_viewport_cpu.cpp, native_geometry_wgpu.cpp, run_native_geometry_wgpu.py, test_native_{actor,effect,hud,primitive,qmap}_geometry.py, test_native_viewport_clip.py.

Integration: at1_scene_lists, at1_widescreen, at1_scene_capture, pointer, HUD, texture labels, resource instrumentation, packaging and manifests, GIF/GS/queue, gpu/hwdraw, dmac/system. Retire obsolete Q38 / atlas / provenance / shadow paths only when replacement owns all consumers and original callbacks and tests prove correctness. Do not apply a blanket deletion list.

## Resume

1. Rebase against the latest main and inspect AGENTS.md / PROJECT_DIRECTION.md.
2. Recover the common ABI, signed viewport clip and renderer ingress, then Qmap and other source owners in independently committed slices.
3. Move the relevant recovered tests into tests/ only when their matching interfaces are restored; restore the remaining tests using source-bound retail differential fixtures.
4. Commit after each verified slice. Run real AOT and WGPU gates, then standard Windows PLAYER and full scene acceptance before deleting live legacy code.
