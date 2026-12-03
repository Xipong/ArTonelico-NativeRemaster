"""Private retail model cull/callers. No ELF or generated game code is embedded."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import hashlib
import os
import re
import subprocess
from struct import iter_unpack

import pytest

ROOT = Path(__file__).resolve().parents[3]


@pytest.fixture(scope='module')
def original_model_fixture(tmp_path_factory):
    tmp_path = tmp_path_factory.mktemp('model-visibility')
    generated = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not generated or not elf.is_file():
        pytest.skip('exact original AT1_ELF and raw AT1_GENERATED required')
    sys.path.insert(0, str(ROOT / 'tools'))
    import instrument_text_units as text_units
    import instrument_widescreen_units as wide
    data = elf.read_bytes()
    assert len(data) == wide.ELF_SIZE and hashlib.sha256(data).hexdigest() == wide.ELF_SHA256
    digests = {
        '000B': 'b0e6a28749830c236883a1c58ee27d0d05a161338bd8b0cb74bc99532aba1aa6',
        '0013': wide.COMPOSITION_UNITS['unit_0013.cpp'],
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
    text_folder = tmp_path / 'text-aot'
    text_units.instrument(generated, text_folder, elf, text_units.snapshot(generated, elf))
    files = {name: (text_folder / name).read_bytes() for name in wide.COMPOSITION_UNITS}
    transformed, hooks = wide.composition_transform(files, apply=True)
    for unit, owner in (('0013', 'model_pass'), ('0014', 'model_pass')):
        name = f'unit_{unit}.cpp'
        native = transformed[name].decode()
        assert wide.composition_original(name, native) == raw[unit]
        assert f'ps2::at1_scene_lists::{owner}(c,' in native
        assert 'Retired source model projection phase' in native
        for lo, _, method in wide.SCENE_LIST_SPANS[name]:
            assert hooks[f'{lo:08X}']['kind'] == f'native scene collection {method}'
            assert hooks[f'{lo:08X}']['legacy_body_executable'] is False
        with pytest.raises(ValueError, match='inverse body drift'):
            wide.composition_original(name, native.replace(
                f'::{owner}(c,', f'::{owner}(c /*drift*/,', 1))

    expected = {0x14f4bc: [0x14fce4, 0x15018c], 0x14fccc: [0x14ff10, 0x150010],
                0x151898: [0x14f4e4, 0x151980], 0x1511f0: [0x14fd0c, 0x150298],
                0x33b9d8: [0x14f9a0, 0x14fc7c, 0x1546b8, 0x33880c, 0x338ba0, 0x338c50, 0x339538],
                0x1505e8: [0x152ca0, 0x2cf9ac, 0x320500],
                0x14f43c: [0x153a5c, 0x2ce97c, 0x32032c],
                0x14fda8: [0x152b48, 0x15410c, 0x2ceca4, 0x320548]}
    callers = {target: [] for target in expected}
    for offset, (word,) in enumerate(iter_unpack('<I', data[:len(data)//4*4])):
        assert word not in expected
        target = (word & 0x3ffffff)*4
        if word >> 26 in (2, 3) and target in callers:
            callers[target].append(0xff000+4*offset)
    assert callers == expected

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
        'original_joint_row': span('008E', 0x33b9d8, 0x33b9e8),
        'original_pivot_row': span('008E', 0x33b9e8, 0x33b9f8),
        'original_animation_track': span('008E', 0x33bbb0, 0x33bbc0),
        'original_animation': span('008E', 0x3394d8, 0x339e90),
        'original_attachment': span('0015', 0x1543a8, 0x1546f0),
        'original_attachment_rotation': span('000B', 0x12dfec, 0x12e070),
        'original_attachment_forward': span('000B', 0x12eb00, 0x12eb94),
        'original_attachment_angles': span('000B', 0x12eb94, 0x12ec28),
        'original_normalize_vector': span('0090', 0x341d00, 0x341d88),
        'original_sin_cos': span('0090', 0x341f90, 0x342008),
        'original_rotate_z': span('0090', 0x342008, 0x3420b0),
        'original_rotate_x': span('0090', 0x3420b0, 0x342158),
        'original_rotate_y': span('0090', 0x342158, 0x342200),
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
    lifecycle = (
        ('model_publish', '0013', 0x14f474, 0x14f498, (0x14f498,)),
        ('model_retire', '0013', 0x14fda8, 0x14fdd4, (0x14fdd4, 0x14fdd8, 0x14fe0c)),
        ('field_activation', '0014', 0x153614, 0x153618, (0x153618,)),
        ('battle_activation', '0073', 0x2ce324, 0x2ce328, (0x2ce328,)),
        ('inventory_selection', '0088', 0x3203fc, 0x320434, ()),
        ('model_micro_selection', '008D', 0x3362d4, 0x3362fc, (0x3362fc,)),
    )
    for unit in {scope[1] for scope in lifecycle}:
        filename = f'unit_{unit}.cpp'
        source = transformed[filename].decode() if filename in transformed else raw[unit]
        composed = graph_unit(filename, source)
        for action, owner, start, end, boundaries in lifecycle:
            if owner != unit:
                continue
            start_label, end_label = f'L_{start:08X}:\n', f'L_{end:08X}:\n'
            stop = ''.join(f'L_{pc:08X}:\n    c.pc={pc:#x}; return;\n' for pc in boundaries)
            for variant, unit_text in (('native', composed), ('original', raw[unit])):
                parts[f'{variant}_{action}'] = unit_text[unit_text.index(start_label):unit_text.index(end_label)]+stop
    bounds = (
        ('model_bounds', '0014', 0x150698, 0x150948),
        ('billboard_bounds', '0014', 0x152480, 0x1525b0),
        ('field_camera_bounds', '0014', 0x153cd8, 0x153d9c),
        ('field_fog_bounds', '0015', 0x154180, 0x154250),
    )
    for action, unit, start, end in bounds:
        filename = f'unit_{unit}.cpp'
        source = transformed[filename].decode() if filename in transformed else raw[unit]
        composed = graph_unit(filename, source)
        start_label, end_label = f'L_{start:08X}:\n', f'L_{end:08X}:\n'
        stop = f'{end_label}    c.pc={end:#x}; return;\n' if 'field_' in action else ''
        parts[f'original_{action}'] = span(unit, start, end)+stop
        parts[f'native_{action}'] = composed[composed.index(start_label):composed.index(end_label)]+stop
    # The source fit routine jumps to its first contributing model outside
    # the reduction's contiguous range. Both paths end at the same camera math.
    parts['original_field_camera_bounds'] += span('0014', 0x153e34, 0x153e64)
    joint_scopes = (
        ('face', 0x14f924, 0x14f99c, 0x14fa04),
        ('advance', 0x14fbf8, 0x14fc78, 0x14fca4),
    )
    generated_joints = graph_unit('unit_0013.cpp', transformed['unit_0013.cpp'].decode())
    for variant,source in (('original',raw['0013']),('native',generated_joints)):
        first,last='L_0014F7C4:\n','L_0014F924:\n'
        parts[f'{variant}_model_camera']=source[source.index(first):source.index(last)]+last+(
            '    c.pc=0x14f924; return;\nL_0014FA04:\n    c.pc=0x14fa04; return;\n')
    for action,unit,start,end in (
        ('model_appearance','0013',0x14fa04,0x14fb78),
        ('field_appearance','0014',0x153b24,0x153c98),
        ('battle_appearance','0073',0x2ceaac,0x2cec0c),
    ):
        filename=f'unit_{unit}.cpp'
        native=generated_joints if unit=='0013' else graph_unit(
            filename,transformed[filename].decode() if filename in transformed else raw[unit])
        first,last=f'L_{start:08X}:\n',f'L_{end:08X}:\n'
        for variant,source in (('original',raw[unit]),('native',native)):
            parts[f'{variant}_{action}']=source[source.index(first):source.index(last)]+last+f'    c.pc={end:#x}; return;\n'
    for action, start, resume, end in joint_scopes:
        for variant in ('original', 'native'):
            source = raw['0013'] if variant == 'original' else generated_joints
            start_label, end_label = f'L_{start:08X}:\n', f'L_{end:08X}:\n'
            parts[f'{variant}_joint_{action}'] = (source[source.index(start_label):source.index(end_label)] +
                end_label + f'    c.pc={end:#x}; return;\n')
    generated_attachment = graph_unit('unit_0015.cpp', raw['0015'])
    start = generated_attachment.index('L_001543A8:\n')
    end = generated_attachment.index('L_001546F0:\n', start)
    parts['native_attachment'] = generated_attachment[start:end]
    generated_clip = graph_unit('unit_008F.cpp', raw['008F'])
    for name,start,end in (('native_blend', 0x33cbc0, 0x33cc88),
                           ('native_blend_joint', 0x33c580, 0x33c5c0),
                           ('native_blend_rigid', 0x33c300, 0x33c398),
                           ('native_blend_scaled', 0x33c398, 0x33c478)):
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
        if name == 'original_animation':
            signature += ',unsigned entry=0x3394d8'
            entries = (0x3394d8, 0x339810, 0x339880, 0x3398d8, 0x339a50, 0x339bc8, 0x339be8, 0x339db0)
            enter = 'switch(entry) { '
            enter += ''.join(f'case {pc:#x}: goto L_{pc:08X}; ' for pc in entries)
            enter += 'default: throw std::runtime_error("unknown Anime leaf"); }\n'
            body = enter + body
        if name == 'native_attachment':
            signature += ',unsigned entry'
            entries = (0x1543a8, 0x154468, 0x1546b4)
            enter = 'switch(entry) { '
            for pc in entries:
                assert f'goto L_{pc:08X};' in generated_attachment[:start]
                enter += f'case {pc:#x}: goto L_{pc:08X}; '
            body = enter + 'default: throw std::runtime_error("unknown attachment entry"); }\n' + body
        if name in ('native_joint_face', 'native_joint_advance'):
            signature += ',unsigned entry'
            _, start, resume, _ = joint_scopes[name == 'native_joint_advance']
            body = (f'switch(entry) {{case {start:#x}: goto L_{start:08X}; '
                    f'case {resume:#x}: goto L_{resume:08X}; '
                    'default: throw std::runtime_error("unknown joint author entry"); }\n') + body
        if name in ('original_model_camera','native_model_camera'):
            signature += ',unsigned entry'
            body = ('switch(entry) { case 0x14f7c4: goto L_0014F7C4; case 0x14f7e0: goto L_0014F7E0; '
                    'default: throw std::runtime_error("unknown model camera entry"); }\n')+body
        if name == 'native_model_bounds':
            signature += ',unsigned entry'
            entries = (0x150698, 0x1506e8, 0x15071c)
            enter = ''.join(f'case {pc:#x}: goto L_{pc:08X}; ' for pc in entries)
            body = ('switch(entry) { '+enter+
                    'default: throw std::runtime_error("unknown bounds loader entry"); }\n') + body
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
    binary = tmp_path / 'model-visibility'
    compiler = os.environ.get('AT1_VISIBILITY_CXX', 'g++')
    subprocess.run([compiler, '-std=c++20', '-mavx2', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                    '-Wno-unused-label', '-Wno-deprecated-declarations', '-Wno-misleading-indentation',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    '-I' + str(ROOT / 'upstream/runtime/engine/include'), '-I' + str(tmp_path),
                    str(ROOT / 'native/at1_widescreen.cpp'),
                    str(ROOT / 'tests/rendering/geometry/native_model_visibility_cpu.cpp'), '-o', str(binary)], check=True)
    return binary, elf


def test_original_model_cull_and_callers(original_model_fixture):
    binary, elf = original_model_fixture
    subprocess.run([str(binary), str(elf)], check=True,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))


def test_retail_animated_appearance_and_mesh(original_model_fixture, tmp_path):
    rpk = os.environ.get('AT1_RPK')
    if not rpk:
        pytest.skip('set AT1_RPK for the original animated cloud and sky meshes')
    from artonelico_resources import decompress_lzr
    binary, elf = original_model_fixture
    assets = (
        ('holse_cloud_03n_va_uv.bin', 0x4acdd000, 23978, '91cd1b9c1da18b066ebfc4d56f131b68013a1e651ac171efb8493e43a6fd6612'),
        ('nearth_03_uv.bin', 0x4958a000, 36424, 'f1d9c6869f5aa936fc580a2ffe482a54b7b3d542988e7c1c54efcdd92f6d722f'),
    )
    paths = []
    with Path(rpk).open('rb') as archive:
        for name, offset, size, digest in assets:
            archive.seek(offset)
            data = archive.read(size)
            assert hashlib.sha256(data).hexdigest() == digest
            path = tmp_path / name
            path.write_bytes(decompress_lzr(data))
            paths.append(path)
    subprocess.run([str(binary), str(elf), '--appearance', *map(str, paths)], check=True,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))


def test_inventory_grathnode_rebuild(original_model_fixture, tmp_path):
    rpk = os.environ.get('AT1_RPK')
    if not rpk:
        pytest.skip('set AT1_RPK for the four retail Inventory models')
    from artonelico_resources import decompress_lzr
    binary, elf = original_model_fixture
    rows = (
        ('blue', 1363105792, 3681, '9e2b48c2c8a1a32bf6e3567b827fe5ba12014b7357b6c7f71ec6d172c2c58ac7'),
        ('green', 1363109888, 3676, 'ceac3a558564f9946c67c7f976a684c075b4d46728dc91cbfaf68e850b3ce526'),
        ('purple', 1363113984, 3680, 'aabe634a2afe698b48de21f3e415fba8ff6ea6b2b159c748ab721f311cd47d36'),
        ('red', 1363118080, 3663, 'ef66b377ecd8871ddb3b4f8b66d2fb8abec2cb8c17362b3b7f7a21e11b216f90'),
    )
    paths = []
    with Path(rpk).open('rb') as archive:
        for color, offset, size, digest in rows:
            archive.seek(offset)
            data = archive.read(size)
            assert hashlib.sha256(data).hexdigest() == digest
            path = tmp_path / f'{color}.bin'
            path.write_bytes(decompress_lzr(data))
            paths.append(path)
    subprocess.run([str(binary), str(elf), *map(str, paths)], check=True,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))



def test_original_auv_material(original_model_fixture, tmp_path):
    rpk = os.environ.get('AT1_RPK')
    if not rpk:
        pytest.skip('set AT1_RPK for the original AUV and HiP model')
    from artonelico_resources import decompress_lzr
    binary, elf = original_model_fixture
    assets = (
        ('uvtest.bin', 0x4d5ef000, 50220, 'ac416ac983c78fc89207fa14a26490bd8e9bc6bc0d61a78c485337400b8e3e5e'),
        ('uvtest.auv', 0x4d5ee800, 35, '75078e38496467cb9683bf3c86813a87cb4d265d445d56c76db98814118d42bc'),
    )
    paths = []
    with Path(rpk).open('rb') as archive:
        for name, offset, size, digest in assets:
            archive.seek(offset)
            data = archive.read(size)
            assert hashlib.sha256(data).hexdigest() == digest
            path = tmp_path / name
            path.write_bytes(decompress_lzr(data))
            paths.append(path)
    subprocess.run([str(binary), str(elf), *map(str, paths)], check=True,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))

def test_native_model_collection_across_resumes(tmp_path):
    binary = tmp_path / 'native-model-collection'
    compiler = os.environ.get('AT1_VISIBILITY_CXX', 'g++')
    subprocess.run([compiler, '-std=c++20', '-mavx2', '-O2', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    '-I' + str(ROOT / 'upstream/runtime/engine/include'),
                    str(ROOT / 'tests/rendering/geometry/native_model_collection_cpu.cpp'), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True, env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0:halt_on_error=1"))
