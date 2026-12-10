"""Field click-to-walk admission, projection, and original sweep hand-off."""
import hashlib
import os
from pathlib import Path
import re
import shlex
import shutil

import pytest
from aot_slices import block, emit_fixture, unit_file
from native_fixture_build import NativeProgram, SANITIZERS, run_native
from native_compilation_fixture import compilation

ROOT = Path(__file__).resolve().parents[2]
INCLUDE = ROOT / 'upstream/runtime/runtime/include'

def build_consumer(src, tmp_path, *, avx=False, extra_sources=()):
    compiler = os.getenv('CXX') or shutil.which('g++') or shutil.which('clang++')
    assert compiler, 'C++20 compiler required'
    flags = ['-O1', '-g', '-Wno-attributes', *SANITIZERS]
    if avx and 'clang' not in Path(shlex.split(compiler)[0]).name:
        cpuinfo = Path('/proc/cpuinfo')
        if not cpuinfo.is_file() or not re.search(r'\bavx2\b', cpuinfo.read_text()):
            pytest.skip('retail VU AOT oracle requires Clang or a GCC AVX2 host')
        flags.append('-mavx2')
    program = NativeProgram((src, *extra_sources), compiler=compiler, flags=tuple(flags),
                            includes=(tmp_path, 'native', INCLUDE, 'upstream/runtime/engine/include'))
    return program.build(tmp_path / src.stem)


def run_consumer(binary, *args):
    run_native(binary, *args, environment={'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})


def cpp_consumer(src, tmp_path, *args, **kwargs):
    run_consumer(build_consumer(src, tmp_path, **kwargs), *args)


@pytest.mark.parametrize('name',('native_field_grid_cpu','native_field_floor_picker_cpu','native_field_pointer_cpu'))
def test_field_portable(tmp_path,name):
    cpp_consumer(ROOT / 'tests' / f'{name}.cpp',tmp_path)

def sha(data):
    return hashlib.sha256(data).hexdigest()

def part(source, lo, hi):
    return source[source.index(f'L_{lo:08X}:\n'):source.index(f'L_{hi:08X}:\n')]

def private_inputs():
    elf = os.environ.get('AT1_ELF') or os.environ.get('AT1_RETAIL_ELF')
    raw = os.environ.get('AT1_GENERATED')
    if not elf or not raw or not os.environ.get('AT1_TRANSLATOR') or not os.environ.get('AT1_ENTRIES'):
        pytest.skip('provide pinned retail translation inputs')
    elf, raw = Path(elf), Path(raw)
    assert sha(elf.read_bytes()) == '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    return elf,raw

@pytest.fixture(scope='module')
def terrain(tmp_path_factory):
    elf, raw = private_inputs()
    assert sha((raw / 'unit_0029.cpp').read_bytes()) == '9ba2558116a4200343620d1ae5c80fe4cf4f5d6681d496c8540a87353eb147bc'
    directory = tmp_path_factory.mktemp('terrain')
    height = (0x1a6320, 0x1a64f4)
    emit_fixture(directory, {
        'height': [height], 'shape': [(0x1a69a8, 0x1a6f50)],
        'query': [(0x19f818, 0x19fba8), height],
    }, namespace='original', boundary='unexpected', elf=elf)
    binary = build_consumer(Path(__file__).with_name('field_terrain.cpp'), directory)
    return lambda probe: run_consumer(binary, probe, elf)


@pytest.fixture(scope='module')
def vectors(tmp_path_factory):
    elf, raw = private_inputs()
    assert sha((raw / 'unit_0016.cpp').read_bytes()) == '6eee63d10c1166845049a93a5105f2ebc3b9572163a8fded4add17bebfe8e9af'
    assert sha((raw / 'unit_0030.cpp').read_bytes()) == 'd909a16d6d746e0607a147eafe6e500b26e5c39a72938d0ff12cd48b44f81441'
    directory = tmp_path_factory.mktemp('vectors')
    emit_fixture(directory, {
        'support': [(0x1a5e74, 0x1a6010), (0x1a6060, 0x1a64f4), (0x1a6668, 0x1a76bc),
                    (0x3cb078, 0x3cb090), (0x3ccd58, 0x3cd168), (0x3ce258, 0x3ce338)],
        'project': [(0x15873c, 0x15884c)],
        'step': [(0x1c1548, 0x1c15a4)],
    }, namespace='original', boundary='step_boundary', elf=elf)
    binary = build_consumer(Path(__file__).with_name('field_vectors.cpp'), directory, avx=True)
    return lambda probe: run_consumer(binary, probe, elf)


def test_field_retail_decoder(terrain):
    terrain('decoder')


def test_field_collision_retail_queries(terrain):
    assert b'at1_field_collision_source::point_height' in compilation('resource', elf=private_inputs()[0]).files['unit_0027.cpp']
    terrain('queries')


def test_field_collision_retail_support(vectors):
    assert b'at1_field_collision_source::support' in compilation('resource', elf=private_inputs()[0]).files['unit_0029.cpp']
    vectors('support')


def test_retail_room_object_membership(tmp_path):
    elf, raw = private_inputs()
    product = compilation('resource', raw=raw, elf=elf)
    spans = ((0x1B16A8, 0x1B18DC), (0x1B1B74, 0x1B1FD8), (0x1B23E4, 0x1B2420),
             (0x1B2DA8, 0x1B2DF8), (0x1B0B04, 0x1B0B40))
    original = (raw / 'unit_002C.cpp').read_text()
    template = (ROOT / 'tests/input/room_objects_oracle.cpp.in').read_text()
    src = tmp_path / 'room-objects-retail.cpp'
    room_unit = 'unit_002F.cpp'
    stock_geometry = (raw / room_unit).read_text()
    native_geometry = product.files[room_unit].decode()
    leaves = ((0x1BCA88, 0x1BCF9C), (0x1BD1F8, 0x1BD6AC))
    leaf = ''.join(part(stock_geometry, *span) for span in leaves)
    native_leaf = ''.join(part(native_geometry, *span) for span in leaves).replace('L_', 'native_')
    src.write_text(template.replace('@CELL_CONTACT@', leaf)
                   .replace('@NATIVE_CELL_CONTACT@', native_leaf)
                   .replace('@ORIGINAL@', ''.join(part(original, *span) for span in spans))
                   .replace('@NATIVE@', ''.join(part(product.files['unit_002C.cpp'].decode(), *span) for span in spans)))
    cpp_consumer(src, tmp_path, elf)


@pytest.mark.parametrize('hotaru', [False, True], ids=['movement', 'hotaru-refusal'])
def test_retail_field_movement(tmp_path, hotaru):
    elf, raw = private_inputs()
    extra_args, extra_sources = [], []
    if hotaru:
        from retail_test_inputs import private_path
        event_dir = os.environ.get('AT1_EVENT_RETAIL_DIR')
        # The ELF names this member at sector 1, length 8114 (descriptor 0x406e34).
        pack = Path(event_dir).parent / 'fpack/qmap_Q01.fp' if event_dir else None
        rpk = private_path('retail-files/RPK.BIN', 'AT1_RPK')
        if pack and pack.is_file():
            event = Path(event_dir) / '433.evd'
            grid = pack.read_bytes()[2048:2048 + 8114]
        elif rpk and rpk.is_file():
            event = tmp_path / '433.evd'
            with rpk.open('rb') as archive:
                archive.seek(1216858112)  # Event/433.evd
                event.write_bytes(archive.read(1160))
                archive.seek(1303502848 + 2048)  # fpack/qmap_Q01.fp + Q01.gmd
                grid = archive.read(8114)
        else:
            pytest.skip('requires installed assets/rpk/Event and fpack, or the original AT1_RPK')
        assert sha(grid) == '01a55871e2b8a66bb188125f8977593f03dad8bd9929d73671bf51a48015ce5b'
        assert sha(event.read_bytes()) == 'ec5a7b29ef3fa540491ab54ea5a5cf384a7f1adcb1e98904165662f3a7350b41'
        grid_path = tmp_path / 'Q01.gmd'
        grid_path.write_bytes(grid)
        extra_args = [event, grid_path]
        extra_sources = [ROOT / 'native/at1_event_script.cpp', ROOT / 'upstream/runtime/engine/event.cpp']
    from native_field_plan import COVERAGE
    product = compilation('resource', raw=raw, elf=elf)
    for pc, method in ((0x1A3B4C, 'sweep'), (0x1A4954, 'strict_terrain_obstacle'),
                       (0x1A4CAC, 'attempt_step'), (0x1A504C, 'classify'), (0x1A5D00, 'edge_displacement'),
                       (0x1A64F4, 'ramp_join'), (0x1B1434, 'wall_covered'), (0x1B268C, 'overlaps_dynamic_volumes')):
        assert f'ps2::at1_field_movement_source::{method}(c);'.encode() in product.files[unit_file(pc)]

    spans = {
        '0028': [(0x1A3B4C, 0x1A4000)],
        '0029': [(0x1A4000, 0x1A4954), (0x1A4CAC, 0x1A555C),
                 (0x1A5D00, 0x1A6010), (0x1A6060, 0x1A6668),
                 (0x1A69A8, 0x1A6F50), (0x1A720C, 0x1A7A84)],
        '002B': [(0x1AF650, 0x1AF7C0)],
        '002C': [(0x1B1238, 0x1B14DC), (0x1B2600, 0x1B26F4), (0x1B2DF8, 0x1B2E38)],
        '002D': [(0x1B5F1C, 0x1B6840)],
        '002F': [(0x1BC278, 0x1BCA88), (0x1BCF9C, 0x1BD1F8)],
        '00B2': [(0x3CB078, 0x3CB090)],
        '00B3': [(0x3CCD58, 0x3CD168), (0x3CE258, 0x3CE338)],
    }
    if hotaru:
        spans['0023'] = [(0x18cf98, 0x18d03c)]
        spans['0024'] = [(0x1920bc, 0x1920dc), (0x192e34, 0x192ebc), (0x193a84, 0x193b1c),
                         (0x193c88, 0x193d40)]
        spans['002B'].append((0x1af104, 0x1af14c))
        spans['002D'].append((0x1b4444, 0x1b447c))

    def replay_unit(unit, intervals):
        source = (raw / f'unit_{unit}.cpp').read_text()
        body = ''.join(block(source, lo, None if hi == 0x1A4000 else hi) for lo, hi in intervals)
        labels = set(re.findall(r'^L_[0-9A-F]{8}:', body, re.M))
        cases = ''.join(line + '\n' for line in source.splitlines()
                        if (match := re.fullmatch(r'    case \d+u: goto (L_[0-9A-F]{8});', line))
                        and match[1] + ':' in labels)
        jumped = re.sub(r'^    \{ const std::uint32_t t = c\.r\[15\]\.w\[0\];.*entries_0029.*$',
                        '    c.pc = c.r[15].w[0]; goto shape_dispatch;', body, flags=re.M)
        if jumped != body:
            shape_cases = ''.join(f'case 0x{label[2:-1]}: goto {label[:-1]};\n' for label in sorted(labels))
            jumped += 'shape_dispatch:\n    switch (c.pc) {\n' + shape_cases + 'default: invalid_entry(c);\n}\n'
        return (f'void unit_{unit}(Cpu& c, unsigned entry, unsigned depth) {{\n'
                f'    switch (entry) {{\n{cases}' +
                ('    case 47u: c.pc = c.r[31].w[0]; return;\n' if unit == '002F' else '') +
                '    default: invalid_entry(c);\n    }\n' + jumped + '}\n')

    declarations = ''.join(f'void unit_{unit}(Cpu&, unsigned, unsigned);\n' for unit in spans)
    if hotaru:
        declarations += 'void unit_000E(Cpu&, unsigned, unsigned);\nvoid unit_0025(Cpu&, unsigned, unsigned);\n'
    original = ('namespace original {\nusing namespace ps2;\n' + declarations +
        '[[noreturn]] void invalid_entry(Cpu& c) { throw std::runtime_error("unexpected retail movement entry "'
        ' + std::to_string(c.pc)); }\n'
        # Step probes fetch the active room. NPC evaluation only calls the
        # obstacle dispatcher with mask 1, which selects the terrain owner.
        'void unit_0026(Cpu& c, unsigned entry, unsigned) {\n'
        '    if (entry == 324) { c.r[2].d[0] = 0xd088a0; c.pc = c.r[31].w[0]; return; }\n'
        '    if (entry != 316 || c.r[4].d[0] != 1) invalid_entry(c);\n'
        '    c.r[4].d[0] = 0xd088a0; ps2::at1_field_collision_source::obstacle(c);\n'
        '}\n' +
        ''.join(replay_unit(unit, intervals) for unit, intervals in spans.items()) + '}\n')
    template = (ROOT / 'tests/input/field_movement_oracle.cpp.in').read_text()
    if hotaru:
        template = template[:template.index('int main(int argc')] + Path(__file__).with_name('hotaru_refusal.cpp.in').read_text()
    src = tmp_path / 'field-motion-retail.cpp'
    src.write_text(template.replace('@ORIGINAL_UNITS@', original)
                   .replace('@RULES@', product.files[COVERAGE].decode()))
    cpp_consumer(src, tmp_path, elf, *extra_args, avx=True, extra_sources=extra_sources)


def test_field_retail_projection(vectors):
    vectors('projection')


def test_field_retail_binding(tmp_path):
    elf,raw=private_inputs()
    from native_compilation_fixture import compilation, assert_raw_mutations_rejected
    from native_input_plan import FIELD_SITES
    from aot_slices import unit_file
    product=compilation('pointer',raw=raw,elf=elf)
    hooks=product.stages['pointer']['hooks']
    for pc in FIELD_SITES:
        event=hooks[f'{pc:08X}']
        assert event['event']=='before' and event['callee'].endswith('.field_observe')
        assert event['arguments']==['cpu','pc']
        assert '.field_observe(' in product.files[unit_file(pc)].decode()
    assert hooks['00199650']['callee']=='ps2::at1_qmap_atlas::prepare_field_world_camera'
    assert hooks['00199650']['result']=='jump:00199754'
    assert_raw_mutations_rejected(tmp_path,[('unit_0030.cpp',product.original['unit_0030.cpp']+b'\n')],raw=raw,elf=elf)

def test_field_retail_motion_call(vectors):
    vectors('motion')
