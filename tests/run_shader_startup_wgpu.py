#!/usr/bin/env python3
"""Compile complete shipping shaders and startup layouts with real wgpu-native.

This is an explicit acceptance command: missing wgpu, an unavailable requested
backend, shader validation errors or SDK drift fail the command, never skip it.
No retail data, game window or user saves are read. This validates shaders and
pipeline layouts; it does not establish Windows gameplay or hardware timing.
The default scope is all shipping startup shaders. --scope native validates
the complete native renderer with both original and HD texture constants.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import time


ROOT = Path(__file__).resolve().parents[1]
GPU = ROOT / 'upstream/runtime/runtime/src/gs/gpu'
BACKENDS = {'vulkan': 'Vulkan', 'gl': 'OpenGL', 'dx12': 'D3D12', 'metal': 'Metal'}


def validate(backend: str, require_dual_source: bool, scope: str = 'all') -> dict:
    # Set before importing wgpu so explicit selection cannot silently choose
    # another backend. The read-back adapter identity is checked below too.
    os.environ['WGPU_BACKEND_TYPE'] = {
        'vulkan': 'Vulkan', 'gl': 'OpenGL', 'dx12': 'D3D12', 'metal': 'Metal',
    }[backend]
    import wgpu
    from wgpu.backends.wgpu_native._ffi import lib_version_info

    pin = ROOT / 'tests/vendor/wgpu-native/manifest.json'
    expected = tuple(int(part) for part in json.loads(pin.read_text())['wgpu_native']['tag'].removeprefix('v').split('.'))
    if tuple(lib_version_info) != expected:
        raise RuntimeError(f'wgpu-native SDK differs from production headers: {lib_version_info}, expected {expected}')
    adapter = wgpu.gpu.request_adapter_sync(power_preference='low-power')
    info = dict(adapter.info)
    if info['backend_type'] != BACKENDS[backend]:
        raise RuntimeError(f'requested {backend}, received {info["backend_type"]}')
    dual = 'dual-source-blending' in adapter.features
    if require_dual_source and not dual:
        raise RuntimeError('dual-source-blending is required for this acceptance run')
    limits = {'max-storage-buffers-per-shader-stage': 8}
    if scope == 'all':
        limits.update({'max-compute-invocations-per-workgroup': 256,
                       'max-compute-workgroup-size-x': 256,
                       'max-compute-workgroup-size-y': 256})
    device = adapter.request_device_sync(
        required_features=['dual-source-blending'] if dual else [],
        required_limits=limits,
    )
    names = ['hwdraw.wgsl', 'hwdraw.cpp', 'hwdraw.hpp']
    if scope == 'all':
        names.extend(['gs.wgsl', 'blit.wgsl', 'window_ui.wgsl', 'gpu.cpp'])
    paths = [GPU / name for name in names]
    paths.extend([pin, Path(__file__)])
    hashes = {str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}
    cases = []

    def check(label, build):
        start = time.monotonic()
        result = build()
        cases.append({'name': label, 'seconds': round(time.monotonic() - start, 6)})
        print(f'PASS {label}', flush=True)
        return result

    if scope == 'all':
        source = (GPU / 'gpu.cpp').read_text()
        entry_table = re.search(r'kEntryPoints\[kPipelines\]\s*=\s*\{([^}]+)\}', source)
        if not entry_table:
            raise RuntimeError('cannot read the production startup entrypoint inventory')
        entrypoints = re.findall(r'"([a-z_]+)"', entry_table[1])
        if not entrypoints or 'raster' not in entrypoints or 'native_ui' not in entrypoints:
            raise RuntimeError('production startup entrypoint inventory is incomplete')

        # Match the production group-0 ABI, including the dynamic 256-byte uniform
        # record. Auto layouts would conceal type/visibility mismatches at startup.
        types = ['storage', 'read-only-storage', 'uniform', 'read-only-storage',
                 'storage', 'storage', 'read-only-storage', 'storage']
        group0 = device.create_bind_group_layout(entries=[
            {'binding': index, 'visibility': wgpu.ShaderStage.COMPUTE,
             'buffer': {'type': kind, 'has_dynamic_offset': index == 2,
                        'min_binding_size': 256 if index == 2 else 0}}
            for index, kind in enumerate(types)
        ])
        layout = device.create_pipeline_layout(bind_group_layouts=[group0])
        gs = check('module/gs', lambda: device.create_shader_module(label='shipping gs.wgsl', code=(GPU / 'gs.wgsl').read_text()))
        constants = {'SCALE': 4, 'TILE': 16, 'EXPLICIT_FMA': False, 'SHARP': 0,
                     'HAS_MIP': False, 'HAS_HD': True, 'HAS_EXACT_RT': True}
        for entry in entrypoints:
            check('gs/' + entry, lambda entry=entry: device.create_compute_pipeline(
                layout=layout, compute={'module': gs, 'entry_point': entry, 'constants': constants}))
        check('gs/raster-mip', lambda: device.create_compute_pipeline(
            layout=layout, compute={'module': gs, 'entry_point': 'raster',
                                    'constants': {**constants, 'HAS_MIP': True, 'HAS_EXACT_RT': False}}))

        group1 = device.create_bind_group_layout(entries=[
            {'binding': 0, 'visibility': wgpu.ShaderStage.COMPUTE,
             'texture': {'sample_type': 'unfilterable-float', 'view_dimension': '2d'}},
            {'binding': 1, 'visibility': wgpu.ShaderStage.COMPUTE,
             'storage_texture': {'access': 'write-only', 'format': 'rgba8unorm', 'view_dimension': '2d'}},
        ])
        canvas_layout = device.create_pipeline_layout(bind_group_layouts=[group0, group1])
        check('gs/pc_scene_canvas', lambda: device.create_compute_pipeline(
            layout=canvas_layout, compute={'module': gs, 'entry_point': 'pc_scene_canvas'}))

    # The only source specialization is the same optional device feature gate
    # used by hwdraw.cpp. Do not replace the complete shader with extracted code.
    hw_source = (GPU / 'hwdraw.wgsl').read_text()
    begin, end = hw_source.index('//DUAL_BEGIN'), hw_source.index('//DUAL_END')
    render_entries = [
        {'binding': index, 'visibility': wgpu.ShaderStage.FRAGMENT | (wgpu.ShaderStage.VERTEX if index == 2 else 0),
         'buffer': {'type': 'uniform' if index == 2 else 'read-only-storage'}}
        for index in range(6)
    ]
    render_entries.append({'binding': 6, 'visibility': wgpu.ShaderStage.FRAGMENT,
                           'texture': {'sample_type': 'unfilterable-float', 'view_dimension': '2d'}})
    render_group = device.create_bind_group_layout(entries=render_entries)
    render_layout = device.create_pipeline_layout(bind_group_layouts=[render_group])
    attributes = [{'shader_location': index, 'format': fmt, 'offset': offset}
                  for index, (fmt, offset) in enumerate([
                      ('float32x2', 0), ('float32', 8), ('float32x4', 12),
                      ('float32x3', 28), ('float32', 40), ('uint32', 44)])]
    variants = [('single', hw_source[:begin] + hw_source[end:])]
    if dual:
        variants.append(('dual', 'enable dual_source_blending;\n' + hw_source))
    for label, code in variants:
        module = check('module/hw-' + label, lambda code=code: device.create_shader_module(code=code))
        target = {'format': 'rgba8unorm'}
        if label == 'dual':
            target['blend'] = {'color': {'src_factor': 'src1', 'dst_factor': 'one-minus-src1', 'operation': 'add'},
                               'alpha': {'src_factor': 'src1-alpha', 'dst_factor': 'one-minus-src1-alpha', 'operation': 'add'}}
        for material, rgba8 in [('original', False), ('hd', True)]:
            for suffix in ('', '_depth'):
                check('hw/' + label + '/' + material + suffix, lambda rgba8=rgba8: device.create_render_pipeline(
                    layout=render_layout,
                    vertex={'module': module, 'entry_point': 'vs' + suffix, 'buffers': [
                        {'array_stride': 48, 'step_mode': 'vertex', 'attributes': attributes}]},
                    fragment={'module': module, 'entry_point': ('fs_dual' if label == 'dual' else 'fs') + suffix,
                              'targets': [target], 'constants': {
                                  'DEPTH_ONLY': False, 'ALPHA_ONLY': False, 'BMODE': 0,
                                  'BFAC': 0, 'BINV': False, 'RND': 0, 'PC_SCENE_RGBA8': rgba8, 'PABE_PASS': 0}},
                    primitive={'topology': 'triangle-list', 'cull_mode': 'none'},
                    depth_stencil={'format': 'depth32float', 'depth_write_enabled': True, 'depth_compare': 'greater-equal'}))

    if scope == 'all':
        present_entries = [
            {'binding': 0, 'visibility': wgpu.ShaderStage.FRAGMENT, 'buffer': {'type': 'read-only-storage'}},
            {'binding': 1, 'visibility': wgpu.ShaderStage.FRAGMENT, 'buffer': {'type': 'uniform'}},
        ]
        overlay = re.search(r'kOverlayShader\s*=\s*R"\((.*?)\)";', source, re.S)
        if not overlay:
            raise RuntimeError('cannot read the complete production overlay shader')
        for label, code in [('blit', (GPU / 'blit.wgsl').read_text()), ('overlay', overlay[1])]:
            entries = list(present_entries)
            if label == 'blit':
                entries.append({'binding': 2, 'visibility': wgpu.ShaderStage.FRAGMENT,
                                'texture': {'sample_type': 'unfilterable-float', 'view_dimension': '2d'}})
            present_group = device.create_bind_group_layout(entries=entries)
            present_layout = device.create_pipeline_layout(bind_group_layouts=[present_group])
            module = check('module/' + label, lambda code=code: device.create_shader_module(code=code))
            for fmt in ('bgra8unorm', 'rgba8unorm'):
                check(label + '/' + fmt, lambda: device.create_render_pipeline(
                    layout=present_layout, vertex={'module': module, 'entry_point': 'vs'},
                    fragment={'module': module, 'entry_point': 'fs', 'targets': [{'format': fmt}]}))

        window_group=device.create_bind_group_layout(entries=[
            {'binding':i,'visibility':wgpu.ShaderStage.FRAGMENT if i==2 else wgpu.ShaderStage.VERTEX|wgpu.ShaderStage.FRAGMENT,
             'buffer':{'type':'read-only-storage' if i else 'uniform',**({'min_binding_size':16} if i==0 else {})}}
            for i in range(3)])
        window_layout=device.create_pipeline_layout(bind_group_layouts=[window_group])
        window=check('module/window-ui',lambda:device.create_shader_module(code=(GPU/'window_ui.wgsl').read_text()))
        for fmt in ('bgra8unorm', 'rgba8unorm'):
            check('window-ui/'+fmt,lambda:device.create_render_pipeline(layout=window_layout,
                vertex={'module':window,'entry_point':'vs'},primitive={'topology':'triangle-list','cull_mode':'none'},
                fragment={'module':window,'entry_point':'fs','targets':[{'format':fmt,'blend':{
                    'color':{'src_factor':'src-alpha','dst_factor':'one-minus-src-alpha','operation':'add'},
                    'alpha':{'src_factor':'one','dst_factor':'one-minus-src-alpha','operation':'add'}}}]}))

    if any(hashlib.sha256(path.read_bytes()).hexdigest() != hashes[str(path.relative_to(ROOT))] for path in paths):
        raise RuntimeError('shipping source changed during shader validation')
    device.destroy()
    description = ('complete shipping WGSL modules and startup pipeline layouts' if scope == 'all' else
                   'complete native renderer WGSL module, production layout, original and HD texture constants')
    return {'scope': description + '; no game or physical GPU acceptance', 'shader_scope': scope,
            'adapter': info, 'wgpu_python': wgpu.__version__, 'wgpu_native': list(lib_version_info),
            'dual_source_checked': dual, 'source_sha256': hashes, 'cases_passed': len(cases), 'cases': cases}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work-dir', required=True, type=Path)
    parser.add_argument('--backend', choices=BACKENDS, default='vulkan')
    parser.add_argument('--scope', choices=('all', 'native'), default='all',
                        help='startup shaders to validate (default: all)')
    parser.add_argument('--require-dual-source', action='store_true')
    args = parser.parse_args()
    args.work_dir.mkdir(parents=True, exist_ok=True)
    report_path = args.work_dir / 'report.json'
    report_path.unlink(missing_ok=True)
    report = validate(args.backend, args.require_dual_source, args.scope)
    report_path.write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
