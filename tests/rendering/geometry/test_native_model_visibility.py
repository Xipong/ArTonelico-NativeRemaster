"""Private retail model cull/callers. No ELF or generated game code is embedded."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import hashlib
import os
import re
from rendering.geometry.geometry_probe import ASAN, INCLUDES, RUNTIME, visibility_probe
from native_fixture_build import NativeProgram, SANITIZERS, WARNINGS, run_native

import pytest
from native_compilation_fixture import compilation

ROOT = Path(__file__).resolve().parents[3]


@pytest.fixture(scope='module')
def original_model_fixture(tmp_path_factory):
    tmp_path = tmp_path_factory.mktemp('model-visibility')
    generated = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not generated or not elf.is_file():
        pytest.skip('exact original AT1_ELF and raw AT1_GENERATED required')
    sys.path.insert(0, str(ROOT / 'tools'))
    from aot_stage import ELF_SIZE, ELF_SHA256
    from ui_source_oracle import wide_features
    data = elf.read_bytes()
    assert len(data) == ELF_SIZE and hashlib.sha256(data).hexdigest() == ELF_SHA256
    digests = {
        '000B': 'b0e6a28749830c236883a1c58ee27d0d05a161338bd8b0cb74bc99532aba1aa6',
        '0013': '793cd929ef03f316d8622248045afe0a0c3c2207938d8ccceaf859ec432820e2',
        '0014': '0caf6b81a85f1db6e42d12d6c127fb5c06af2602ecb4899441ed2b2f459a8a61',
        '0015': 'dae468eb77a96afc69a7fd1f94ef6b7c83f111a2dc71bf317f309e62f72ad304',
        '0073': '04679c3553a307ad9f944d3476edbcb8d9eeca2ee2d32fc9ce280ad01e878cba',
        '0088': 'e074ab38d97db079adac9d6b4922caa74cf963d8f2c3de54bd4db822422eb462',
        '008D': '46abb7e92b6ceceedb507c0f23714fb57d11f68a04654c794a962810ada55872',
        '008E': 'd73ae8fc68d1a8660c10466b5370276ccb41071b6b29c0894ada163ef6dd21f5',
        '008F': '52d759c7dbeb77d99a95ad003109abb681addca819c889e8a5f6b2cea12a9c53',
        '0090': 'e8b4bb0aba3a9eb45fb597e37ed6b7d7a4d648de078ca522cb6974a094a3416f',
    }
    raw = {unit: (Path(generated) / f'unit_{unit}.cpp').read_text() for unit in digests}
    for unit, digest in digests.items(): assert hashlib.sha256(raw[unit].encode()).hexdigest() == digest
    _, transformed = wide_features(raw=Path(generated), elf=elf)

    def span(unit, start, end):
        text = raw[unit]
        return text[text.index(f'L_{start:08X}:\n'):text.index(f'L_{end:08X}:\n')]

    parts = {
        'original_matrix': span('0014', 0x151898, 0x151a3c),
        'original_scroll': span('0014', 0x152250, 0x152480),
        'original_first_coefficient': span('008E', 0x33b8f8, 0x33b928),
        'original_angles': span('000B', 0x12e070, 0x12e1f8),
        'original_translate': span('0090', 0x341ec0, 0x341ef0),
        'original_sin_cos': span('0090', 0x341f90, 0x342008),
        'original_rotate_z': span('0090', 0x342008, 0x3420b0),
        'original_rotate_x': span('0090', 0x3420b0, 0x342158),
        'original_rotate_y': span('0090', 0x342158, 0x342200),
        'original_cull': span('0013', 0x14f4bc, 0x14f7c4),
        'original_sort': span('000B', 0x12ec28, 0x12ec9c),
        'original_model': span('0013', 0x14fccc, 0x14fd2c),
        'original_sorted': span('0014', 0x1500b8, 0x1505e8),
        'original_guardband': span('000B', 0x12c914, 0x12c970),
        'original_clip_matrix': span('0090', 0x341c70, 0x341cb8),
        'original_clip_bounds': span('0090', 0x342898, 0x342988),
        'original_clip_copy': span('0090', 0x341ef0, 0x341f00),
        'original_eye_copy': span('0090', 0x342788, 0x3427d8),
        'original_hrchy': span('008E', 0x338c18, 0x338cf0),
        'original_joint_pose': span('008E', 0x3387d0, 0x338c18),
        'original_axis_quaternions': span('008E', 0x338e90, 0x338f98),
        'original_compose_quaternions': span('008E', 0x338f98, 0x339058),
        'original_normal_root': span('008E', 0x339058, 0x339090),
        'original_pivot': span('008E', 0x339090, 0x339120),
        'original_joint_matrix': span('008E', 0x339120, 0x339220),
        'original_normal_matrix': span('008E', 0x339220, 0x3392c0),
        'original_copy_matrix': span('0090', 0x341f00, 0x341f58),
        'original_identity_matrix': span('0090', 0x341f68, 0x341f90),
        'original_multiply_scalar': span('0090', 0x3427d8, 0x342898),
        'original_transform_vector': span('0090', 0x341c40, 0x341c70),
        'original_clip_row': span('008E', 0x33b998, 0x33b9b0),
        'original_blend': span('008F', 0x33cbc0, 0x33cc88),
        'original_blend_joint': span('008F', 0x33c580, 0x33c5c0),
        'original_blend_rigid': span('008F', 0x33c300, 0x33c398),
        'original_blend_scaled': span('008F', 0x33c398, 0x33c478),
        'original_blend_basis': span('008F', 0x33c5c0, 0x33c648),
        'original_blend_vu_input': span('008F', 0x33c4a8, 0x33c4f0),
        'original_dynamic_init': span('008F', 0x33c478, 0x33c4a8),
        'original_dynamic_identity': span('008F', 0x33cf98, 0x33cff0),
        'original_dynamic_single': span('008F', 0x33c648, 0x33c708),
        'original_dynamic_weighted': span('008F', 0x33c708, 0x33c8a0),
        'original_dynamic_normalized': span('008F', 0x33c8a0, 0x33c960),
        'original_dynamic_normal': span('008F', 0x33c960, 0x33c9d0),
        'original_dynamic_blend': span('008F', 0x33c9d0, 0x33cbc0),
        'original_joint_row': span('008E', 0x33b9d8, 0x33b9e8),
        'original_pivot_row': span('008E', 0x33b9e8, 0x33b9f8),
        'original_animation_track': span('008E', 0x33bbb0, 0x33bbc0),
        'original_animation': span('008E', 0x3394d8, 0x339e90),
        'original_attachment': span('0015', 0x1543a8, 0x1546f0),
        'original_attachment_rotation': span('000B', 0x12dfec, 0x12e070),
        'original_attachment_forward': span('000B', 0x12eb00, 0x12eb94),
        'original_attachment_angles': span('000B', 0x12eb94, 0x12ec28),
        'original_normalize_vector': span('0090', 0x341d00, 0x341d88),
        'original_part': span('008E', 0x33b7d0, 0x33b800),
        'original_section': span('008E', 0x33b800, 0x33b888),
        'original_descriptor': span('008E', 0x33b888, 0x33b8d8),
        'original_position': span('008E', 0x33b928, 0x33b938),
    }
    clip = raw['008E'][raw['008E'].index('L_0033BDF8:\n'):]
    tail = '    [[clang::musttail]] return unit_008F(c, 1u, depth);\n}\n\n}\n'
    assert clip.endswith(tail)
    parts['original_clip'] = clip[:-len(tail)] + span('008F', 0x33c000, 0x33c018)
    from instrument_authored_effect_units import HIP_REBUILT_SHAPE_UNIT, graph_unit
    # Compose each unit once, then cut matched original/native fragments.
    scopes = (
        ('model_publish', '0013', 0x14f474, 0x14f498, (0x14f498,)),
        ('model_retire', '0013', 0x14fda8, 0x14fdd4, (0x14fdd4, 0x14fdd8, 0x14fe0c)),
        ('field_activation', '0014', 0x153614, 0x153618, (0x153618,)),
        ('battle_activation', '0073', 0x2ce324, 0x2ce328, (0x2ce328,)),
        ('inventory_selection', '0088', 0x3203fc, 0x320434, ()),
        ('model_micro_selection', '008D', 0x3362d4, 0x3362fc, (0x3362fc,)),
        ('model_bounds', '0014', 0x150698, 0x150948, ()),
        ('billboard_bounds', '0014', 0x152480, 0x1525b0, ()),
        ('field_camera_bounds', '0014', 0x153cd8, 0x153d9c, (0x153d9c,)),
        ('field_fog_bounds', '0015', 0x154180, 0x154250, (0x154250,)),
        ('model_camera', '0013', 0x14f7c4, 0x14f924, (0x14f924, 0x14fa04)),
        ('model_appearance', '0013', 0x14fa04, 0x14fb78, (0x14fb78,)),
        ('field_appearance', '0014', 0x153b24, 0x153c98, (0x153c98,)),
        ('battle_appearance', '0073', 0x2ceaac, 0x2cec0c, (0x2cec0c,)),
        ('joint_face', '0013', 0x14f924, 0x14fa04, (0x14fa04,)),
        ('joint_advance', '0013', 0x14fbf8, 0x14fca4, (0x14fca4,)),
    )
    for unit in sorted({scope[1] for scope in scopes}):
        filename = f'unit_{unit}.cpp'
        source = transformed[filename].decode() if filename in transformed else raw[unit]
        composed = graph_unit(filename, source)
        if unit == '0013':
            generated_joints = composed
        for action, owner, start, end, boundaries in scopes:
            if owner != unit:
                continue
            start_label, end_label = f'L_{start:08X}:\n', f'L_{end:08X}:\n'
            stop = ''.join(f'L_{pc:08X}:\n    c.pc={pc:#x}; return;\n' for pc in boundaries)
            for variant, unit_text in (('native', composed), ('original', raw[unit])):
                parts[f'{variant}_{action}'] = unit_text[unit_text.index(start_label):unit_text.index(end_label)]+stop
    # The source fit routine jumps to its first contributing model outside
    # the reduction's contiguous range. Both paths end at the same camera math.
    parts['original_field_camera_bounds'] += span('0014', 0x153e34, 0x153e64)
    generated_attachment = graph_unit('unit_0015.cpp', raw['0015'])
    start = generated_attachment.index('L_001543A8:\n')
    end = generated_attachment.index('L_001546F0:\n', start)
    parts['native_attachment'] = generated_attachment[start:end]
    blend = (0x33c9d0, 0x33cac0)
    camera = (0x14f7c4, 0x14f7e0)
    dispatch = {
        'original_dynamic_blend': blend,
        'native_dynamic_blend': blend,
        'original_animation': (0x3394d8, 0x339810, 0x339880, 0x3398d8, 0x339a50, 0x339bc8, 0x339be8, 0x339db0),
        'native_attachment': (0x1543a8, 0x154468, 0x1546b4),
        'native_joint_face': (0x14f924, 0x14f99c),
        'native_joint_advance': (0x14fbf8, 0x14fc78),
        'original_model_camera': camera,
        'native_model_camera': camera,
        'native_model_bounds': (0x150698, 0x1506e8, 0x15071c),
    }
    for pc in dispatch['native_attachment']:
        assert f'goto L_{pc:08X};' in generated_attachment[:start]
    generated_clip = graph_unit('unit_008F.cpp', raw['008F'])
    for name,start,end in (('native_blend', 0x33cbc0, 0x33cc88),
                           ('native_dynamic_blend', 0x33c9d0, 0x33cbc0)):
        parts[name] = generated_clip[generated_clip.index(f'L_{start:08X}:\n'):generated_clip.index(f'L_{end:08X}:\n')]
    cop = (ROOT / 'upstream/runtime/runtime/src/cop.cpp').read_text()
    output = 'namespace ps2 {\n' + cop[cop.index('std::uint32_t cfc2('):cop.index('bool vu0_busy(')] + '}\n'
    for name, body in parts.items():
        invoke = 'attachment_call' if name in (
            'native_attachment', 'native_joint_face', 'native_joint_advance','native_model_bounds',
            'original_model_camera','native_model_camera') else 'model_call'
        body = re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
                      rf'{invoke}(c, \1);', body)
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
        if entries := dispatch.get(name):
            signature += ',unsigned entry'
            if name.endswith('_dynamic_blend') or name == 'original_animation':
                signature += f'={entries[0]:#x}'
            cases = ''.join(f'case {pc:#x}: goto L_{pc:08X}; ' for pc in entries)
            invalid = f'default: throw std::runtime_error("unknown {name} entry");'
            body = f'switch(entry) {{ {cases}{invalid} }}\n' + body
        output += f'namespace {name} {{ using namespace ps2; void run({signature}) {{\n{body}}} }}\n'

    generated_order = graph_unit(HIP_REBUILT_SHAPE_UNIT, raw['0014'])
    assert 'ps2::hip_pose::query_attachment(c)' in generated_attachment
    assert 'ps2::hip_scene::advance_model_uv(c); return;' in generated_order
    assert 'ps2::hip_scene::seed_shape_coefficients(' in generated_order
    generated_pose = graph_unit('unit_008E.cpp', raw['008E'])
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
        body = span('0014', start, end)
        body = re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
                      r'rebuild_call(c, \1);', body)
        assert not re.search(r'\bdepth\b', body)
        output += 'namespace ' + name + ' { using namespace ps2; void run(Cpu &c) {\n'+body+'} }\n'
    (tmp_path / 'model_visibility_aot.inc').write_text(output)
    sys.path.insert(0, str(ROOT / 'tests'))
    from native_model_shape_extract import write_shape_aot
    write_shape_aot(Path(generated), tmp_path / 'shape_packet_aot.inc')
    return visibility_probe(tmp_path, 'model', 'g++'), elf


def _run_model(fixture, *args):
    run_native(*fixture, *args, environment=ASAN, timeout=None)


def test_original_model_cull_and_callers(original_model_fixture):
    _run_model(original_model_fixture)


def _run_assets(fixture, tmp_path, assets, *args):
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
    _run_model(fixture, *args, *paths)


def test_retail_animated_appearance_and_mesh(original_model_fixture, tmp_path):
    _run_assets(original_model_fixture, tmp_path, (
        ('holse_cloud_03n_va_uv.bin', 0x4acdd000, 23978, '91cd1b9c1da18b066ebfc4d56f131b68013a1e651ac171efb8493e43a6fd6612'),
        ('nearth_03_uv.bin', 0x4958a000, 36424, 'f1d9c6869f5aa936fc580a2ffe482a54b7b3d542988e7c1c54efcdd92f6d722f'),
    ), '--appearance')


def test_inventory_grathnode_rebuild(original_model_fixture, tmp_path):
    _run_assets(original_model_fixture, tmp_path, (
        ('blue.bin', 1363105792, 3681, '9e2b48c2c8a1a32bf6e3567b827fe5ba12014b7357b6c7f71ec6d172c2c58ac7'),
        ('green.bin', 1363109888, 3676, 'ceac3a558564f9946c67c7f976a684c075b4d46728dc91cbfaf68e850b3ce526'),
        ('purple.bin', 1363113984, 3680, 'aabe634a2afe698b48de21f3e415fba8ff6ea6b2b159c748ab721f311cd47d36'),
        ('red.bin', 1363118080, 3663, 'ef66b377ecd8871ddb3b4f8b66d2fb8abec2cb8c17362b3b7f7a21e11b216f90'),
    ))


def test_original_auv_material(original_model_fixture, tmp_path):
    _run_assets(original_model_fixture, tmp_path, (
        ('uvtest.bin', 0x4d5ef000, 50220, 'ac416ac983c78fc89207fa14a26490bd8e9bc6bc0d61a78c485337400b8e3e5e'),
        ('uvtest.auv', 0x4d5ee800, 35, '75078e38496467cb9683bf3c86813a87cb4d265d445d56c76db98814118d42bc'),
    ))


test_native_model_collection_across_resumes = NativeProgram(
    (Path(__file__).with_name('native_model_collection_cpu.cpp'),), INCLUDES,
    ('-mavx2', '-O2', *WARNINGS, *SANITIZERS), compiler='g++', compiler_env='AT1_VISIBILITY_CXX',
    timeout=None,
).test(environment=ASAN, timeout=None)


test_sparse_depth_bucket_order = NativeProgram(
    (Path(__file__).with_name('depth_buckets_cpu.cpp'),), (RUNTIME,),
    ('-O2', *WARNINGS, *SANITIZERS), compiler='g++', compiler_env='AT1_VISIBILITY_CXX', timeout=None,
).test(timeout=None)
