"""Private retail model cull/callers. No ELF or generated game code is embedded."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import hashlib
from itertools import groupby
import os
import re
from time import perf_counter
from rendering.geometry.geometry_probe import (
    ASAN, INCLUDES, RUNTIME, retarget_boundary, visibility_inputs, visibility_probe,
)
from native_fixture_build import NativeProgram, SANITIZERS, WARNINGS, run_native
from rendering.geometry.model_fixture_partition import ModelFunction, write_model_units

import pytest
from aot_slices import block, unit_file
from native_compilation_fixture import compilation



# Only these retail helpers can be called from another model routine.
# A helper's first instruction is also its guest dispatch address.
MODEL_CALLS = (
    ('attachment_rotation', 0x12dfec, 0x12e070),
    ('angles', 0x12e070, 0x12e1f8),
    ('attachment_forward', 0x12eb00, 0x12eb94),
    ('attachment_angles', 0x12eb94, 0x12ec28),
    ('sort', 0x12ec28, 0x12ec9c),
    ('cull', 0x14f4bc, 0x14f7c4),
    ('matrix', 0x151898, 0x151a3c),
    ('joint_pose', 0x3387d0, 0x338c18),
    ('axis_quaternions', 0x338e90, 0x338f98),
    ('compose_quaternions', 0x338f98, 0x339058),
    ('normal_root', 0x339058, 0x339090),
    ('pivot', 0x339090, 0x339120),
    ('joint_matrix', 0x339120, 0x339220),
    ('normal_matrix', 0x339220, 0x3392c0),
    ('part', 0x33b7d0, 0x33b800),
    ('section', 0x33b800, 0x33b888),
    ('descriptor', 0x33b888, 0x33b8d8),
    ('first_coefficient', 0x33b8f8, 0x33b928),
    ('position', 0x33b928, 0x33b938),
    ('clip_row', 0x33b998, 0x33b9b0),
    ('joint_row', 0x33b9d8, 0x33b9e8),
    ('pivot_row', 0x33b9e8, 0x33b9f8),
    ('animation_track', 0x33bbb0, 0x33bbc0),
    ('blend_rigid', 0x33c300, 0x33c398),
    ('blend_scaled', 0x33c398, 0x33c478),
    ('dynamic_init', 0x33c478, 0x33c4a8),
    ('blend_vu_input', 0x33c4a8, 0x33c4f0),
    ('blend_joint', 0x33c580, 0x33c5c0),
    ('blend_basis', 0x33c5c0, 0x33c648),
    ('dynamic_single', 0x33c648, 0x33c708),
    ('dynamic_weighted', 0x33c708, 0x33c8a0),
    ('dynamic_normalized', 0x33c8a0, 0x33c960),
    ('dynamic_normal', 0x33c960, 0x33c9d0),
    ('dynamic_identity', 0x33cf98, 0x33cff0),
    ('transform_vector', 0x341c40, 0x341c70),
    ('clip_matrix', 0x341c70, 0x341cb8),
    ('normalize_vector', 0x341d00, 0x341d88),
    ('translate', 0x341ec0, 0x341ef0),
    ('clip_copy', 0x341ef0, 0x341f00),
    ('copy_matrix', 0x341f00, 0x341f58),
    ('identity_matrix', 0x341f68, 0x341f90),
    ('sin_cos', 0x341f90, 0x342008),
    ('rotate_z', 0x342008, 0x3420b0),
    ('rotate_x', 0x3420b0, 0x342158),
    ('rotate_y', 0x342158, 0x342200),
    ('eye_copy', 0x342788, 0x3427d8),
    ('multiply_scalar', 0x3427d8, 0x342898),
    ('clip_bounds', 0x342898, 0x342988),
)


def model_timing(label, seconds):
    print(f'AT1_FIXTURE_TIMING {label} {seconds:.3f}s', flush=True)


def test_attachment_uses_decoded_restore_boundary():
    product = compilation('authored_effect')
    plan = product.stages['authored_effect']['native_plan']
    # A local edge into the original LD run must not add a dispatch slot or
    # revive the retired joint-row continuation at 1546C0.
    assert plan['ranges']['001546B4'] == {'end': '001546CC', 'retired': 'trap'}
    assert plan['hooks']['001546B4']['result'] == 'jump:001546CC'
    assert plan['hooks']['001546E8']['callee'] == 'ps2::hip_pose::charge_attachment_export'
    unit = 'unit_0015.cpp'
    entries = rb'case (\d+)u: goto L_(00154[3456][0-9A-F]{2});'
    original = re.findall(entries, product.original[unit])
    assert original and re.findall(entries, product.files[unit]) == original


@pytest.fixture(scope='module')
def original_model_fixture(tmp_path_factory):
    tmp_path = tmp_path_factory.mktemp('model-visibility')
    started = perf_counter()
    generated, elf, _ = visibility_inputs()
    from ui_source_oracle import wide_features
    digests = {
        '000B': 'ddd7f1fef7c54f4657cd7d7d56df9d9ff3142b1f4f408ce4c3d937e7a1e0edf6',
        '0013': 'acf31c86f16585cfd60b2ed25d1c09ea064799a6dd3e070b1da242e5ce1f10e3',
        '0014': '9e1b766da499e055a6512ac805713ddb2ee4f7ff297f339a135caec550478d1e',
        '0015': '936d51f887d73692be35455803eaeb91a75a3607e6471a285ba32b92b37a58a4',
        '0073': '2ecd4ca03854848efe166ab80e2be06d0369930a8810949a50bb1875e2503556',
        '0088': 'aa38eb94a201051dec492159906bfc11e7014a80c064a22e740392b6d103573a',
        '008D': '4cf0e44a88872572580aad54d7ecc1d5b09dd08f1955555d7baaedb08ef7c90b',
        '008E': '3dd366b5f9ebaaf936eef3859330526b5f172b1429b6645d6030096ffdd99756',
        '008F': '8631c7f1b655c0dbbc5b63d1899d6e6950085a7512a3343d6a593115e6af9b97',
        '0090': 'e16f360d3b543a198621b43c94260e583550931039251e07b4da9930d2a2e206',
    }
    raw = {}
    for unit, digest in digests.items():
        filename = f'unit_{unit}.cpp'
        raw[filename] = (generated / filename).read_text()
        assert hashlib.sha256(raw[filename].encode()).hexdigest() == digest
    model_timing('authenticate-input', perf_counter() - started)
    started = perf_counter()
    _, transformed = wide_features(raw=generated, elf=elf)
    model_timing('wide-features', perf_counter() - started)
    started = perf_counter()

    def span(start, end):
        return block(raw[unit_file(start)], start, end)

    # Root-only excerpts are driven by their individual test scenarios.
    parts = {
        'original_scroll': span(0x152250, 0x152480),
        'original_model': span(0x14fccc, 0x14fd2c),
        'original_sorted': span(0x1500b8, 0x1505e8),
        'original_guardband': span(0x12c914, 0x12c970),
        'original_hrchy': span(0x338c18, 0x338cf0),
        'original_blend': span(0x33cbc0, 0x33cc88),
        'original_dynamic_blend': span(0x33c9d0, 0x33cbc0),
        'original_animation': span(0x3394d8, 0x339e90),
        'original_attachment': span(0x1543a8, 0x1546f0),
    }
    for name, start, end in MODEL_CALLS:
        parts[f'original_{name}'] = span(start, end)
    clip_unit = raw['unit_008E.cpp']
    clip = clip_unit[clip_unit.index('L_0033BDF8:\n'):]
    tail = '    [[clang::musttail]] return unit_008F(c, 1u, depth);\n}\n\n}\n'
    assert clip.endswith(tail)
    parts['original_clip'] = clip[:-len(tail)] + span(0x33c000, 0x33c018)
    from instrument_authored_effect_units import HIP_REBUILT_SHAPE_UNIT, graph_unit
    # Compose each unit once, then cut matched original/native fragments.
    scopes = (
        ('model_publish', 0x14f474, 0x14f498, (0x14f498,)),
        ('model_retire', 0x14fda8, 0x14fdd4, (0x14fdd4, 0x14fdd8, 0x14fe0c)),
        ('field_activation', 0x153614, 0x153618, (0x153618,)),
        ('battle_activation', 0x2ce324, 0x2ce328, (0x2ce328,)),
        ('inventory_selection', 0x3203fc, 0x320434, ()),
        ('model_micro_selection', 0x3362d4, 0x3362fc, (0x3362fc,)),
        ('model_bounds', 0x150698, 0x150948, ()),
        ('billboard_bounds', 0x152480, 0x1525b0, ()),
        ('field_camera_bounds', 0x153cd8, 0x153d9c, (0x153d9c,)),
        ('field_fog_bounds', 0x154180, 0x154250, (0x154250,)),
        ('model_camera', 0x14f7c4, 0x14f924, (0x14f924, 0x14fa04)),
        ('model_appearance', 0x14fa04, 0x14fb78, (0x14fb78,)),
        ('field_appearance', 0x153b24, 0x153c98, (0x153c98,)),
        ('battle_appearance', 0x2ceaac, 0x2cec0c, (0x2cec0c,)),
        ('joint_face', 0x14f924, 0x14fa04, (0x14fa04,)),
        ('joint_advance', 0x14fbf8, 0x14fca4, (0x14fca4,)),
    )
    for filename, rows in groupby(sorted(scopes, key=lambda row: row[1]), key=lambda row: unit_file(row[1])):
        source = transformed[filename].decode() if filename in transformed else raw[filename]
        composed = graph_unit(filename, source)
        if filename == 'unit_0013.cpp':
            generated_joints = composed
        for action, start, end, boundaries in rows:
            stop = ''.join(f'L_{pc:08X}:\n    c.pc={pc:#x}; return;\n' for pc in boundaries)
            parts[f'native_{action}'] = block(composed, start, end) + stop
            parts[f'original_{action}'] = span(start, end) + stop
    # The source fit routine jumps to its first contributing model outside
    # the reduction's contiguous range. Both paths end at the same camera math.
    parts['original_field_camera_bounds'] += span(0x153e34, 0x153e64)
    authored = compilation('authored_effect', raw=generated, elf=elf)
    generated_attachment = authored.files['unit_0015.cpp'].decode('ascii')
    start = generated_attachment.index('L_001543A8:\n')
    end = generated_attachment.index('L_001546F0:\n', start)
    parts['native_attachment'] = generated_attachment[start:end]
    blend = (0x33c9d0, 0x33cac0)
    camera = (0x14f7c4, 0x14f7e0)
    dispatch = {
        'original_dynamic_blend': blend,
        'native_dynamic_blend': blend,
        'original_animation': (0x3394d8, 0x339810, 0x339880, 0x3398d8, 0x339a50, 0x339bc8, 0x339be8, 0x339db0),
        'native_attachment': (0x1543a8, 0x154468, 0x154474, 0x154480, 0x15454c, 0x1546b4, 0x1546c0),
        'native_joint_face': (0x14f924, 0x14f99c),
        'native_joint_advance': (0x14fbf8, 0x14fc78),
        'original_model_camera': camera,
        'native_model_camera': camera,
        'native_model_bounds': (0x150698, 0x1506e8, 0x15071c),
    }
    # Animation's initial entry is test-only. Its internal continuations may
    # call back into the same body using the actual guest PC.
    calls = [f'case {pc:#x}: return original_{name}::run(c);\n' for name, pc, _ in MODEL_CALLS]
    calls.extend(f'case {pc:#x}: return original_animation::run(c, address);\n'
                 for pc in dispatch['original_animation'][1:])
    (tmp_path / 'model_visibility_calls.inc').write_text(''.join(calls))
    for pc in dispatch['native_attachment']:
        assert f'goto L_{pc:08X};' in generated_attachment[:start]
    generated_clip = graph_unit('unit_008F.cpp', raw['unit_008F.cpp'])
    for name,start,end in (('native_blend', 0x33cbc0, 0x33cc88),
                           ('native_dynamic_blend', 0x33c9d0, 0x33cbc0)):
        parts[name] = block(generated_clip, start, end)
    functions = []
    for name, body in parts.items():
        invoke = 'attachment_call' if name in (
            'native_attachment', 'native_joint_face', 'native_joint_advance','native_model_bounds',
            'original_model_camera','native_model_camera') else 'model_call'
        body = retarget_boundary(body, invoke)
        body = body.replace('[[clang::musttail]] return unit_0093(c, 11u, depth);',
                            'model_call(c, 0x0034C158u); return;')
        body = body.replace('[[clang::musttail]] return unit_0090(c, 162u, depth);',
                            'model_call(c, 0x00341EF0u); return;')
        if name == 'original_animation':
            indexed = re.search(r'\{ const std::uint32_t t = c.r\[4\].w\[0\];  c.pc = t; .*?\}', body)
            assert indexed
            end = body.index('\nL_003395FC:', indexed.start())
            branches = (0x3395fc, 0x339610, 0x3396a4, 0x339738, 0x3397c4)
            switch = '    switch(c.r[4].w[0]) { '
            switch += ''.join(f'case {pc:#x}: goto L_{pc:08X}; ' for pc in branches)
            switch += 'default: throw std::runtime_error("unknown retail Anime interpolation"); }'
            body = body[:indexed.start()] + switch + body[end:]
        assert not re.search(r'\bdepth\b', body)
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        assert set(re.findall(r'goto (L_[0-9A-F]+)', body)) <= labels
        signature = 'Cpu &c'
        default_entry = None
        if entries := dispatch.get(name):
            signature += ',unsigned entry'
            if name.endswith('_dynamic_blend') or name == 'original_animation':
                default_entry = entries[0]
            cases = ''.join(f'case {pc:#x}: goto L_{pc:08X}; ' for pc in entries)
            invalid = f'default: throw std::runtime_error("unknown {name} entry");'
            body = f'switch(entry) {{ {cases}{invalid} }}\n' + body
        functions.append(ModelFunction(name, signature, body, default_entry))

    generated_order = graph_unit(HIP_REBUILT_SHAPE_UNIT, raw['unit_0014.cpp'])
    assert 'ps2::hip_pose::query_attachment(c)' in generated_attachment
    assert 'ps2::hip_scene::advance_model_uv(c); return;' in generated_order
    assert 'ps2::hip_scene::seed_shape_coefficients(' in generated_order
    generated_pose = graph_unit('unit_008E.cpp', raw['unit_008E.cpp'])
    assert all(f'ps2::hip_pose::{method}(' in generated_pose for method in
               ('update_hierarchy_node', 'update_animation_node'))
    assert '0x0033B9D8u; return;' not in generated_joints
    assert '0x0033B9D8u; return;' not in generated_pose
    assert 'ps2::hip_pose::update_visibility(' in generated_clip
    assert 'Retired HiP pose graphics continuation' in generated_clip
    assert all(f'ps2::hip_scene::{method}(c); return;' in generated_order for method in
               ('admit_model_order', 'retire_model_order'))
    assert 'ps2::hip_scene::update_model_order(' not in generated_order
    for name, start, end in (('original_rebuild', 0x150a24, 0x151134),
                             ('original_triangle_order', 0x1511f0, 0x15181c)):
        body = span(start, end)
        body = retarget_boundary(body, 'rebuild_call')
        assert not re.search(r'\bdepth\b', body)
        functions.append(ModelFunction(name, 'Cpu &c', body))
    model_sources = write_model_units(tmp_path, functions,
                                      set(parts) | {'original_rebuild', 'original_triangle_order'})
    model_timing('model-extract', perf_counter() - started)
    from native_model_shape_extract import SPANS, shape_function_bodies
    started = perf_counter()
    shape_functions = [ModelFunction(name, 'Cpu &c', body)
                       for name, body in shape_function_bodies(generated)]
    shape_sources = write_model_units(tmp_path, shape_functions,
                                      {name for name, *_ in SPANS} | {'resident_callback'},
                                      partitions=1, stem='shape_packet')
    model_timing('shape-extract', perf_counter() - started)
    started = perf_counter()
    binary = visibility_probe(tmp_path, 'model', 'g++', timing=model_timing,
                              extra_sources=(*model_sources, *shape_sources), jobs=4)
    model_timing('build-total', perf_counter() - started)
    return binary, elf


def _run_model(fixture, marker, *args):
    started = perf_counter()
    run_native(*fixture, *args, environment=ASAN, timeout=None, expect=(f'{marker} checks PASS (ASan/UBSan)',))
    model_timing('execute-oracle', perf_counter() - started)


def test_original_model_cull_and_callers(original_model_fixture):
    _run_model(original_model_fixture, 'original model AOT visibility')


def _run_assets(fixture, tmp_path, marker, assets, *args):
    rpk = os.environ.get('AT1_RPK')
    if not rpk:
        pytest.skip('set AT1_RPK for retail HiP models')
    from artonelico_resources import decompress_lzr
    paths = []
    with Path(rpk).open('rb') as archive:
        for name, offset, size, digest in assets:
            archive.seek(offset)
            data = archive.read(size)
            assert hashlib.sha256(data).hexdigest() == digest
            path = tmp_path / name
            path.write_bytes(decompress_lzr(data))
            paths.append(path)
    _run_model(fixture, marker, *args, *paths)


def test_retail_animated_appearance_and_mesh(original_model_fixture, tmp_path):
    _run_assets(original_model_fixture, tmp_path, 'retail animated resource', (
        ('holse_cloud_03n_va_uv.bin', 0x4acdd000, 23978, '91cd1b9c1da18b066ebfc4d56f131b68013a1e651ac171efb8493e43a6fd6612'),
        ('nearth_03_uv.bin', 0x4958a000, 36424, 'f1d9c6869f5aa936fc580a2ffe482a54b7b3d542988e7c1c54efcdd92f6d722f'),
    ), '--appearance')


def test_inventory_grathnode_rebuild(original_model_fixture, tmp_path):
    _run_assets(original_model_fixture, tmp_path, 'retail Inventory constructor and native publication', (
        ('blue.bin', 1363105792, 3681, '9e2b48c2c8a1a32bf6e3567b827fe5ba12014b7357b6c7f71ec6d172c2c58ac7'),
        ('green.bin', 1363109888, 3676, 'ceac3a558564f9946c67c7f976a684c075b4d46728dc91cbfaf68e850b3ce526'),
        ('purple.bin', 1363113984, 3680, 'aabe634a2afe698b48de21f3e415fba8ff6ea6b2b159c748ab721f311cd47d36'),
        ('red.bin', 1363118080, 3663, 'ef66b377ecd8871ddb3b4f8b66d2fb8abec2cb8c17362b3b7f7a21e11b216f90'),
    ))


def test_original_auv_material(original_model_fixture, tmp_path):
    _run_assets(original_model_fixture, tmp_path, 'retail HiP UV author and phase', (
        ('uvtest.bin', 0x4d5ef000, 50220, 'ac416ac983c78fc89207fa14a26490bd8e9bc6bc0d61a78c485337400b8e3e5e'),
        ('uvtest.auv', 0x4d5ee800, 35, '75078e38496467cb9683bf3c86813a87cb4d265d445d56c76db98814118d42bc'),
    ))


test_native_model_collection_across_resumes = NativeProgram(
    (Path(__file__).with_name('native_model_collection_cpu.cpp'),), INCLUDES,
    ('-mavx2', '-O2', *WARNINGS, *SANITIZERS), compiler='g++', compiler_env='AT1_VISIBILITY_CXX',
    timeout=None,
).test(environment=ASAN, timeout=None,
       expect=('Native model collection, callback resume, thread interleave, and checkpoints PASS',))


test_sparse_depth_bucket_order = NativeProgram(
    (Path(__file__).with_name('depth_buckets_cpu.cpp'),), (RUNTIME,),
    ('-O2', *WARNINGS, *SANITIZERS), compiler='g++', compiler_env='AT1_VISIBILITY_CXX', timeout=None,
).test(timeout=None, expect=('Sparse depth bucket order PASS',))
