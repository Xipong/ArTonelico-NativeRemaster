#!/usr/bin/env python3
"""Install the same passive observer semantics in disposable baseline/candidate trees.

This changes no renderer decisions. It does not enable AT1_RENDER_TAIL_TRACE,
draw_trace::Frame, scene audit, captures, fixed sampling or reuse flags. All
anchors are checked before any writes. Keep the emitted manifest with the run.
"""
import argparse
import hashlib
import json
from pathlib import Path

BASE = Path("upstream/runtime/runtime")
SCENE = BASE / "src/render/gpu/scene"
TRACE = BASE / "include/ps2/at1_scene_trace.hpp"
HEADER = BASE / "include/ps2/at1_source_demand_probe.hpp"
PREFIX = "ps2::source_demand_probe::"


def sha(text):
    return hashlib.sha256(text.encode()).hexdigest()


def transform(tree):
    original = {}
    changed = {}

    def load(path):
        text = (tree / path).read_text()
        original[path] = text
        changed[path] = text
        return text

    def edit(path, old, new, count=1):
        text = changed[path]
        if text.count(old) != count:
            raise ValueError(f"Unsupported observer anchor: {path}: {old!r}, expected {count}, got {text.count(old)}")
        changed[path] = text.replace(old, new)

    trace = load(TRACE)
    frame_range = '#include "ps2/source_frame_range.hpp"'
    if frame_range not in trace:
        frame_range = '#include "source_frame_range.hpp"'
    edit(TRACE, frame_range, frame_range + '\n#include "at1_source_demand_probe.hpp"')
    edit(TRACE, 'inline void start(PendingSource source) {', 'inline void start(PendingSource source) {\n    source_demand_probe::start();')
    edit(TRACE, 'inline void finish(std::FILE *out) noexcept {', 'inline void finish(std::FILE *out) noexcept {\n    source_demand_probe::finish(out);')
    edit(TRACE, 'class Scope {\n    Key key_;', 'class Scope {\n    source_demand_probe::SourceScope probe_scope_;\n    Key key_;')
    edit(TRACE, 'explicit Scope(std::uint64_t source,std::uint64_t epoch=0,std::uint64_t output=0) noexcept {',
         'explicit Scope(std::uint64_t source,std::uint64_t epoch=0,std::uint64_t output=0) noexcept\n        :probe_scope_(source,epoch,output) {')

    path = SCENE / "visual_record.cpp"
    source = load(path)
    variant = ('pending-recipe' if 'depth.pending_recipe' in source else
               'pending-writer' if 'depth.pending_writer' in source else 'pending-banks')
    candidate = variant != 'pending-banks'
    if variant == 'pending-recipe':
        painter = 'void paint_source_bank(At1VkEncoder encoder,Gen &surface,bool observed,bool depth_requested) {'
        if painter not in source:
            painter = 'void paint_source_bank(At1VkEncoder encoder,Gen &surface,bool observed,bool depth_requested=false) {'
        if painter not in source:
            painter = ('void paint_source_bank(At1VkEncoder encoder,Gen &surface,bool observed,bool depth_requested,\n'
                       '        const OwnedScene::Execution *prepared,bool allow_restore) {')
            edit(path, '    if (restore_recorded_source_depth(encoder,*scene,depth,execution)) {',
                 '    if (restore_recorded_source_depth(encoder,*scene,depth,execution)) {\n'
                 '        '+PREFIX+'depth_restore(depth,*scene);')
        paint_flags = '(depth_requested && !surface.color_resource ? 4u : 0u)'
        completed_flags = '(published_depth ? 16u : 0u) | '+paint_flags
    else:
        painter = 'void paint_source_bank(At1VkEncoder encoder,Gen &surface,bool observed) {'
        paint_flags = '0'
        completed_flags = '('+('owns_depth && ' if candidate else '')+'scene->uses_shared_source_depth() ? 16u : 0u)'
    edit(path, painter, painter+'\n    '+PREFIX+'bank_event('+PREFIX+'Kind::paint,surface,0,'+paint_flags+');')
    edit(path, '    surface.source_paint.scene=scene;',
         '    '+PREFIX+'bank_event('+PREFIX+'Kind::complete,surface,0,'+completed_flags+');\n    surface.source_paint.scene=scene;')
    edit(path, 'void materialize_visual_surface(At1VkEncoder encoder,Gen &surface,bool observed) {',
         'void materialize_visual_surface(At1VkEncoder encoder,Gen &surface,bool observed) {\n    const '+PREFIX+'Request probe_request(&surface,'+PREFIX+'Demand::color);')
    depth_entry = 'void materialize_shared_depth(At1VkEncoder encoder,SceneDepth &depth) {'
    if variant == 'pending-recipe':
        edit(path, depth_entry, depth_entry+'\n    const '+PREFIX+'DepthRequest probe_request(&depth);')
    else:
        pending = 'depth.pending_writer' if candidate else '(depth.pending_banks.empty() ? nullptr : depth.pending_banks.back())'
        edit(path, depth_entry, depth_entry+'\n    const '+PREFIX+'Request probe_request('+pending+','+PREFIX+'Demand::depth);')
    record_tail = ('    if (!source_raster) {\n'
                   '        canvas_replay_params.flush();\n'
                   '        field_params.flush();\n'
                   '        flush_world_parameters();\n'
                   '    }\n'
                   '    return true;\n'
                   '} catch (const std::exception &error) {')
    if record_tail not in source:
        record_tail = record_tail.replace('    return true;', '    geometry_reads.finish();\n    return true;')
    private_record = ',bool(physical && !physical->color_resource && '+PREFIX+'demand=='+PREFIX+'Demand::depth)' if variant == 'pending-recipe' else ''
    edit(path, record_tail,
         record_tail.replace('    return true;',
             '    '+PREFIX+'record(*this,bool(physical),bool(source_raster),output.generation(),game_time_ns'+private_record+');\n    return true;'))
    private_restore = ',0,(!surface.color_resource && '+PREFIX+'demand=='+PREFIX+'Demand::depth ? 4u : 0u)' if variant == 'pending-recipe' else ''
    if 'static bool restore_source(' in source:
        # A combined restore returns to the caller for both hits and misses.
        # Observe the hit where the owning surface and plane are still known.
        tail = '        published_depth=owns_depth;\n    }'
        edit(path, tail, tail+' else {\n        '+PREFIX+'bank_event('+PREFIX+'Kind::restore,surface'+private_restore+');\n    }')
        depth_hit = '    if (restore_source(encoder,*scene,&depth,nullptr,nullptr,execution)) {'
        edit(path, depth_hit, depth_hit+'\n        '+PREFIX+'depth_restore(depth,*scene);')
    else:
        edit(path, '    surface.source_paint.raster_current=geometry->raster_only;\n    return true;',
             '    surface.source_paint.raster_current=geometry->raster_only;\n    '+PREFIX+'bank_event('+PREFIX+'Kind::restore,surface'+private_restore+');\n    return true;')

    path = SCENE / "source_record.cpp"
    load(path)
    edit(path, '        const LOp &op = LV.ops[LV.cursor++];',
         '        const LOp &op = LV.ops[LV.cursor++];\n        const '+PREFIX+'Cause probe_cause(unsigned(op.kind));')
    edit(path, '        const auto resolve=[&](Gen *surface) {',
         '        const auto resolve=[&](Gen *surface) {\n            const '+PREFIX+'Request probe_request(surface,'+PREFIX+'Demand::color);')
    depth_entry = '        const auto resolve_depth=[&](Gen *surface) {'
    if variant == 'pending-recipe':
        edit(path, depth_entry, depth_entry+'\n            const '+PREFIX+'DepthRequest probe_request(surface ? surface->depth_owner.get() : nullptr);')
    else:
        pending = 'surface->depth_owner->pending_writer' if candidate else '(surface->depth_owner->pending_banks.empty() ? nullptr : surface->depth_owner->pending_banks.back())'
        edit(path, depth_entry, depth_entry+'\n            auto *probe_writer=surface && surface->depth_owner ? '+pending+' : nullptr;\n            const '+PREFIX+'Request probe_request(probe_writer ? probe_writer : surface,'+PREFIX+'Demand::depth);')
    if not candidate:
        edit(path, '            const auto consume=[&](Gen *old,bool required) {',
             '            const auto consume=[&](Gen *old,bool required) {\n'
             '                const bool probe_color=old==op.src && (color || (retained && !replaced.color));\n'
             '                const '+PREFIX+'Detail probe_detail(probe_color ? 0u : (old==source && source ? 2u : 1u));')

    # These are recipe/lifetime boundaries, not claims about completed GPU
    # reads. The parser can still attach a later submitted display-source read
    # to a retired bank. Missing boundaries remain window-end/unknown.
    path = SCENE / "state.hpp"
    load(path)
    edit(path, '#include "visual.hpp"', '#include "visual.hpp"\n#include "ps2/at1_source_demand_probe.hpp"')
    edit(path, '    void defer_visual(std::shared_ptr<const OwnedScene> scene) {',
         '    void defer_visual(std::shared_ptr<const OwnedScene> scene) {\n        if(!visual_dirty && pending_visual) '+PREFIX+'bank_event('+PREFIX+'Kind::replaced,*this);')
    edit(path, '    ~Gen() {', '    ~Gen() {\n        if(pending_visual) '+PREFIX+'bank_event('+PREFIX+'Kind::retired,*this);')

    path = BASE / "src/render/gpu/hwdraw.cpp"
    load(path)
    edit(path, '    const auto release_history=[](Gen &g) {',
         '    const auto release_history=[](Gen &g) {\n        if(g.pending_visual) '+PREFIX+'bank_event('+PREFIX+'Kind::retired,g);')

    path = BASE / "src/render/gpu/display/presentation.cpp"
    load(path)
    edit(path, '    const auto receipts=encode_picture(image_encoder.get(),drawable.texture(),g_picture,params,image,content);',
         '    const auto receipts=encode_picture(image_encoder.get(),drawable.texture(),g_picture,params,image,content);\n'
         '    if(image.source_pixels) '+PREFIX+'display(image.generation,output.scene().get());')

    path = SCENE / "motion.cpp"
    load(path)
    edit(path, 'bool motion_snapshot_seed(At1VkEncoder enc,Gen &g,SeedRole role) {',
         'bool motion_snapshot_seed(At1VkEncoder enc,Gen &g,SeedRole role) {\n    const '+PREFIX+'Cause probe_cause(100);')

    path = SCENE / "surfaces.cpp"
    load(path)
    edit(path, 'SceneColorRead ordered_color_read(live::Gen &bank,bool depth) {',
         'SceneColorRead ordered_color_read(live::Gen &bank,bool depth) {\n'
         '    const '+PREFIX+'Cause probe_cause(102);\n'
         '    '+PREFIX+'bank_event('+PREFIX+'Kind::reader,bank,unsigned(depth));')
    edit(path, 'void scene_export_depth(At1VkEncoder encoder,std::uint64_t resource) {',
         'void scene_export_depth(At1VkEncoder encoder,std::uint64_t resource) {\n    const '+PREFIX+'Cause probe_cause(101);')

    path = BASE.parent / 'core/runtime/src/render/gpu/surface_worker.hpp'
    if not (tree / path).is_file():
        path = BASE / 'src/render/gpu/surface_worker.hpp'
    load(path)
    edit(path, '#include "ps2/at1_hitch_history.hpp"',
         '#include "ps2/at1_hitch_history.hpp"\n#include "ps2/at1_source_demand_probe.hpp"')
    acquire = '                at1VkSurfaceGetCurrentTexture(surface_, true, &acquisition_.image);'
    edit(path, acquire, acquire+'\n                if(acquisition_.image.texture) '+PREFIX+'drawable_acquired();')
    present = '                completion_.status = at1VkSurfacePresent(surface_);'
    edit(path, present, present+'\n                '+PREFIX+'drawable_presented(completion_.status == At1VkStatus_Success);')
    edit(path, '                if (stale.image.texture) at1VkTextureRelease(stale.image.texture);',
         '                if (stale.image.texture) {\n'
         '                    at1VkTextureRelease(stale.image.texture);\n'
         '                    '+PREFIX+'drawable_discarded(phase == Phase::discarding ? 0u : phase == Phase::configuring ? 1u : 2u);\n'
         '                }')

    if (tree / HEADER).exists():
        raise ValueError("Observer header already exists; start with a clean disposable tree")
    changed[HEADER] = Path(__file__).with_name(HEADER.name).read_text()
    return original, changed, variant


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path)
    parser.add_argument("--manifest", required=True, type=Path)
    parser.add_argument("--check", action="store_true", help="validate anchors and report edits without writing")
    args = parser.parse_args()
    original, changed, variant = transform(args.tree.resolve())
    manifest = {
        "observer": "source-demand-v1", "variant": variant,
        "source_family": "main-c7ca8fc7c90d6bec7495fdcfa16a2ee282d072cc",
        "semantics": "passive source requests, completed physical/visual record calls, output restores, forced predecessor paints and later observed reads",
        "range_environment": "AT1_SOURCE_DEMAND=1:<source_frame_cap>",
        "tail_trace_required": False, "scene_trace_required": False,
        "script_sha256": hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
        "files": [{"path": str(path), "before_sha256": sha(original[path]) if path in original else None,
                   "after_sha256": sha(text)} for path, text in changed.items()],
    }
    if args.check:
        print(json.dumps(manifest, indent=2))
        return
    for path, text in changed.items():
        (args.tree / path).write_text(text)
    args.manifest.write_text(json.dumps(manifest, indent=2)+"\n")
    print(args.manifest)


if __name__ == "__main__":
    main()
