"""Field click-to-walk admission, projection, and original sweep hand-off."""
import hashlib
import importlib.util
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[2]
INCLUDE = ROOT / 'upstream/runtime/runtime/include'

def cpp_consumer(src, tmp_path, *args, avx=False, name=None, extra_sources=()):
    compiler = shlex.split(os.environ['CXX']) if os.environ.get('CXX') else [shutil.which('g++') or shutil.which('clang++')]
    assert compiler[0], 'C++20 compiler required'
    if avx:
        # The original production VU helper uses GCC AVX2 intrinsics when
        # building with GCC rather than Clang; avoid unhandled generic builtin.
        cpuinfo = Path('/proc/cpuinfo')
        if 'clang' not in Path(compiler[0]).name:
            if not cpuinfo.is_file() or not re.search(r'\bavx2\b',cpuinfo.read_text()):
                pytest.skip('retail VU AOT oracle requires Clang or a GCC AVX2 host')
            compiler += ['-mavx2']
    out = tmp_path / (name or src.stem)
    subprocess.run([*compiler, '-std=c++20','-O1','-g','-Wno-attributes',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                    '-I'+str(ROOT/'native'),'-I'+str(INCLUDE),'-I'+str(ROOT/'upstream/runtime/engine/include'),
                    str(src), *extra_sources, '-o',str(out)],
                   check=True,timeout=120)
    subprocess.run([str(out),*map(str,args)],check=True,timeout=30,
                   env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))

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
    if not elf or not raw: pytest.skip('provide pinned AT1_ELF and AT1_GENERATED')
    elf, raw = Path(elf), Path(raw)
    assert sha(elf.read_bytes()) == '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    return elf,raw

def test_field_retail_decoder(tmp_path):
    elf,raw=private_inputs()
    data=(raw/'unit_0029.cpp').read_bytes()
    assert sha(data)=='9ba2558116a4200343620d1ae5c80fe4cf4f5d6681d496c8540a87353eb147bc'
    s=data.decode()
    shape=part(s,0x1a69a8,0x1a6f50)
    edge,=[line for line in shape.splitlines() if 'entries_0029' in line]
    cases=''.join(f'case 0x{l}:goto L_{l};' for l in re.findall(r'^L_([A-F0-9]+):',shape,re.M))
    # The same original jump-table RAM load precedes bounded local dispatch.
    shape=shape.replace(edge,'switch(c.r[15].w[0]){'+cases+'default:throw std::runtime_error("out of shape closure");}')
    template=(ROOT/'tests/native_field_grid_oracle.cpp.in').read_text()
    src=tmp_path/'field-grid-retail.cpp'
    src.write_text(template.replace('@HEIGHT@',part(s,0x1a6320,0x1a64f4)).replace('@SHAPE@',shape))
    cpp_consumer(src,tmp_path,elf)


def test_field_collision_retail_queries(tmp_path, monkeypatch):
    elf, raw = private_inputs()
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    import instrument_resource_units as resources

    original = (raw / resources.COLLISION_OWNER).read_text()
    image = resources.profiles.validate_elf(elf.read_bytes(), resources.PROFILE)
    resources.instrument_field_collision(original, image)
    height = part((raw / 'unit_0029.cpp').read_text(), 0x1A6320, 0x1A64F4)
    queries = part(original, 0x19F818, 0x19FBA8)
    template = (ROOT / 'tests/input/field_collision_oracle.cpp.in').read_text()
    src = tmp_path / 'field-collision-retail.cpp'
    src.write_text(template.replace('@HEIGHT@', height).replace('@QUERIES@', queries))
    cpp_consumer(src, tmp_path, elf)


def test_field_collision_retail_support(tmp_path, monkeypatch):
    elf, raw = private_inputs()
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    import instrument_resource_units as resources

    original = (raw / resources.FIELD_SUPPORT_OWNER).read_text()
    image = resources.profiles.validate_elf(elf.read_bytes(), resources.PROFILE)
    resources.instrument_field_support(original, image)

    source = ''.join(part(original, lo, hi) for lo, hi in (
        (0x1A5E74, 0x1A6010), (0x1A6060, 0x1A64F4), (0x1A6668, 0x1A76BC),
    ))
    cases = ''.join(f'case 0x{label}: goto L_{label};\n'
                    for label in re.findall(r'^L_([0-9A-F]{8}):', source, re.MULTILINE))
    source, jumps = re.subn(r'^    \{ const std::uint32_t t = c\.r\[15\].w\[0\];.*entries_0029.*$',
                           '    c.pc = c.r[15].w[0]; goto shape_dispatch;', source, flags=re.MULTILINE)
    assert jumps > 2
    source += 'shape_dispatch:\n    switch (c.pc) {\n' + cases + \
        'default: throw std::runtime_error("unexpected source shape dispatch");\n}\n'
    angle = part((raw / 'unit_00B2.cpp').read_text(), 0x3CB078, 0x3CB090)
    math = (raw / 'unit_00B3.cpp').read_text()
    trig = part(math, 0x3CCD58, 0x3CD168) + part(math, 0x3CE258, 0x3CE338)
    src = tmp_path / 'field-support-retail.cpp'
    template = (ROOT / 'tests/input/field_support_oracle.cpp.in').read_text()
    src.write_text(template.replace('@FIELD_SOURCE@', source).replace('@ANGLE_WRAPPER@', angle)
                   .replace('@TRIGONOMETRY@', trig))
    cpp_consumer(src, tmp_path, elf, avx=True)

def test_retail_room_object_membership(tmp_path, monkeypatch):
    elf, raw = private_inputs()
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    import instrument_resource_units as resources

    image = resources.profiles.validate_elf(elf.read_bytes(), resources.PROFILE)
    units = resources.room_objects
    native = {}
    for name in units.SPANS:
        native[name] = units.instrument_unit((raw / name).read_text(), name, image)

    spans = ((0x1B16A8, 0x1B18DC), (0x1B1B74, 0x1B1FD8), (0x1B23E4, 0x1B2420),
             (0x1B2DA8, 0x1B2DF8), (0x1B0B04, 0x1B0B40))
    original = (raw / 'unit_002C.cpp').read_text()
    template = (ROOT / 'tests/input/room_objects_oracle.cpp.in').read_text()
    src = tmp_path / 'room-objects-retail.cpp'
    room_unit = 'unit_002F.cpp'
    stock_geometry = (raw / room_unit).read_text()
    native_geometry = resources.room_geometry.instrument_unit(stock_geometry, room_unit)
    leaves = ((0x1BCA88, 0x1BCF9C), (0x1BD1F8, 0x1BD6AC))
    leaf = ''.join(part(stock_geometry, *span) for span in leaves)
    native_leaf = ''.join(part(native_geometry, *span) for span in leaves).replace('L_', 'native_')
    src.write_text(template.replace('@CELL_CONTACT@', leaf)
                   .replace('@NATIVE_CELL_CONTACT@', native_leaf)
                   .replace('@ORIGINAL@', ''.join(part(original, *span) for span in spans))
                   .replace('@NATIVE@', ''.join(part(native['unit_002C.cpp'], *span) for span in spans)))
    cpp_consumer(src, tmp_path, elf)


@pytest.mark.parametrize('hotaru', [False, True], ids=['movement', 'hotaru-refusal'])
def test_retail_field_movement(tmp_path, monkeypatch, hotaru):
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
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    import instrument_resource_units as resources

    image = resources.profiles.validate_elf(elf.read_bytes(), resources.PROFILE)
    movement = resources.field_movement
    files = {name: (raw / name).read_bytes() for name in movement.SPANS}
    rules = movement.validate(files, image)
    for unit, encoded in files.items():
        source = encoded.decode()
        if unit in (resources.SCENE_OWNER, resources.ACTOR_DEBUG_OWNER):
            source = resources.instrument_scene_registry(source, unit)
        if unit == resources.FIELD_SUPPORT_OWNER:
            source = resources.instrument_field_support(source, image)
        if unit in resources.room_objects.SPANS:
            source = resources.room_objects.instrument_unit(source, unit, image)
        result = movement.instrument_unit(source, unit, rules)
        for lo, _, adapter in movement.SPANS[unit]:
            if adapter:
                assert f'{movement.API}::{adapter}(c);' in result
            else:
                assert f'L_{lo:08X}:\n    set32' not in result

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
        body = ''.join(movement.original_span(source, lo, hi) for lo, hi in intervals)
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
                   .replace('@RULES@', movement.native_rules_source(rules)))
    cpp_consumer(src, tmp_path, elf, *extra_args, avx=True, extra_sources=extra_sources)


def test_field_retail_projection(tmp_path):
    _,raw=private_inputs()
    data=(raw/'unit_0016.cpp').read_bytes()
    assert sha(data)=='6eee63d10c1166845049a93a5105f2ebc3b9572163a8fded4add17bebfe8e9af'
    template=(ROOT/'tests/native_field_projection_oracle.cpp.in').read_text()
    src=tmp_path/'field-projection-retail.cpp'
    src.write_text(template.replace('@PROJECTION@',part(data.decode(),0x15873c,0x15884c)))
    cpp_consumer(src,tmp_path,avx=True)

def test_field_retail_binding():
    elf,raw=private_inputs()
    sp=importlib.util.spec_from_file_location('field_binding_under_test',ROOT/'tools/instrument_pointer_units.py')
    i=importlib.util.module_from_spec(sp)
    sp.loader.exec_module(i)
    files={name:(raw/name).read_bytes() for name in i.FIELD_UNITS}
    changed,hooks=i.instrument_field(files,elf.read_bytes())
    assert len(changed)==2 and len(hooks)==6
    for name,(_,sites) in i.FIELD_UNITS.items():
        inverse=changed[name].decode().removeprefix(i.DESKTOP_INCLUDE)
        for pc in sites:
            assert hooks[f'{pc:08X}']['unit']==name
            call=f'    {i.DESKTOP_SESSION}.field_observe(c, 0x{pc:08X}u, {i.MUTABLE_RAM});\n'
            assert inverse.count(call)==1
            inverse=inverse.replace(call,'',1)
        if name == i.FIELD_CAMERA_UNIT:
            original=files[name].decode().split(i.FIELD_CAMERA_BEGIN,1)[1].split(i.FIELD_CAMERA_END,1)[0]
            assert inverse.count(i.FIELD_CAMERA_CALL)==1
            inverse=inverse.removeprefix(i.FIELD_CAMERA_INCLUDE).replace(i.FIELD_CAMERA_CALL,original,1)
        assert inverse.encode()==files[name]
    bad=dict(files)
    bad['unit_0030.cpp']+=b'\n'
    with pytest.raises(ValueError,match='pinned field AOT source drift'):
        i.instrument_field(bad,elf.read_bytes())

def test_field_retail_motion_call(tmp_path):
    _,raw=private_inputs()
    data=(raw/'unit_0030.cpp').read_bytes()
    assert sha(data)=='d909a16d6d746e0607a147eafe6e500b26e5c39a72938d0ff12cd48b44f81441'
    template=(ROOT/'tests/native_field_move_oracle.cpp.in').read_text()
    src=tmp_path/'field-move-retail.cpp'
    src.write_text(template.replace('@STEP@',part(data.decode(),0x1c1548,0x1c15a4)))
    cpp_consumer(src,tmp_path,avx=True)
