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
                0x151898: [0x14f4e4, 0x151980], 0x1511f0: [0x14fd0c, 0x150298]}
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
        'original_part': span('008E', 0x33b7d0, 0x33b800),
        'original_section': span('008E', 0x33b800, 0x33b888),
        'original_descriptor': span('008E', 0x33b888, 0x33b8d8),
    }
    clip = raw['008E'][raw['008E'].index('L_0033BDF8:\n'):]
    tail = '    [[clang::musttail]] return unit_008F(c, 1u, depth);\n}\n\n}\n'
    assert clip.endswith(tail)
    parts['original_clip'] = clip[:-len(tail)] + span('008F', 0x33c000, 0x33c018)
    cop = (ROOT / 'upstream/runtime/runtime/src/cop.cpp').read_text()
    output = 'namespace ps2 {\n' + cop[cop.index('std::uint32_t cfc2('):cop.index('bool vu0_busy(')] + '}\n'
    for name, body in parts.items():
        body = re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',
                      r'model_call(c, \1);', body)
        assert not re.search(r'\bdepth\b', body)
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        assert set(re.findall(r'goto (L_[0-9A-F]+)', body)) <= labels
        output += 'namespace ' + name + ' { using namespace ps2; void run(Cpu &c) {\n' + body + '} }\n'
    from instrument_authored_effect_units import HIP_REBUILT_SHAPE_UNIT, graph_unit
    generated_order = graph_unit(HIP_REBUILT_SHAPE_UNIT, raw['0014'])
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


def test_native_model_collection_across_resumes(tmp_path):
    binary = tmp_path / 'native-model-collection'
    compiler = os.environ.get('AT1_VISIBILITY_CXX', 'g++')
    subprocess.run([compiler, '-std=c++20', '-mavx2', '-O2', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
                    '-I' + str(ROOT / 'upstream/runtime/engine/include'),
                    str(ROOT / 'tests/rendering/geometry/native_model_collection_cpu.cpp'), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True, env=dict(os.environ, ASAN_OPTIONS="detect_leaks=0:halt_on_error=1"))
