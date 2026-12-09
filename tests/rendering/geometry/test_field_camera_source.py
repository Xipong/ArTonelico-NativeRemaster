"""Compare authored camera values with the exact retail constructor and inverse."""
import hashlib
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]
PINS = {
    'unit_0028.cpp': 'abb3d488bd063d72309291d8f13f09873ae90608afe2aa00d7a0e539df4c12c4',
    'unit_0026.cpp': '53106ecfb500faed7449154091949ea020188ee4150cb0fd4e0172d0f8a44651',
    'unit_0090.cpp': 'e8b4bb0aba3a9eb45fb597e37ed6b7d7a4d648de078ca522cb6974a094a3416f',
    'unit_000B.cpp': 'b0e6a28749830c236883a1c58ee27d0d05a161338bd8b0cb74bc99532aba1aa6',
}


def battle_stage_binding(tmp_path, elf_path, generated):
    sys.path.insert(0, str(ROOT / 'tools'))
    from instrument_field_rooms import instrument
    from instrument_scene_units import block, instrument_world_free
    import resource_profile as profile

    image = profile.validate_elf(Path(elf_path).read_bytes(), profile.load_profile())
    root = Path(generated)
    battle = (root / 'unit_0033.cpp').read_bytes()
    assert hashlib.sha256(battle).hexdigest() == 'd36526c68f08a6fa264dcddd356117d9a25625274070050664c96ffd548d078b'
    battle = battle.decode()
    scene = (root / 'unit_0037.cpp').read_text()
    owned = instrument(scene, 'unit_0037.cpp', image)
    free = instrument_world_free((root / 'unit_00B6.cpp').read_text(), image)

    def body(unit, first, last):
        return block(unit, first, last).split('\n', 1)[1]

    fixture = ''.join(f'void {name}(Cpu &c, auto {callee}, unsigned depth=0) {{\n' +
                      body(battle, lo, hi) + '}\n'
                      for name, callee, lo, hi in (
                          ('retail_battle_transition', 'unit_0033', 0x1cdaec, 0x1cdb0c),
                          ('retail_battle_stage_argument', 'unit_0037', 0x1ce6e8, 0x1ce724),
                          ('retail_post_battle_stage_upload', 'unit_0037', 0x1ce43c, 0x1ce454),
                      ))
    fixture += 'void native_stage_publish(Cpu &c) {\n' + body(owned, 0x1dcc88, 0x1dccbc) + '}\n'
    for name, source in (('retail', scene), ('native', owned)):
        read = body(source, 0x1dd90c, 0x1dd95c).split('    c.budget -= 5;', 1)[0]
        fixture += f'unsigned {name}_stage_layers(Cpu &c) {{\n' + read + '    return c.r[15].w[0];\n}\n'
    release = body(free, 0x3dbf5c, 0x3dbfb4).split('    set32(c.r[7]', 1)[0]
    fixture += 'void native_stage_release(Cpu &c) {\n' + release + '}\n'
    (tmp_path / 'retail_battle_stage.inc').write_text(fixture)


def test_field_world_projection_consumer(tmp_path):
    target = tmp_path / 'field-world-projection'
    elf, generated = os.environ.get('AT1_ELF'), os.environ.get('AT1_GENERATED')
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
               '-ffp-contract=off', '-Wall', '-Wextra', '-Werror',
               '-fsanitize=undefined', '-fno-sanitize-recover=all',
               '-I', str(ROOT / 'native'), '-I', str(ROOT / 'upstream/runtime/runtime/include'),
               str(ROOT / 'tests/rendering/geometry/field_world_projection_cpu.cpp'), '-o', str(target)]
    if elf and generated:
        battle_stage_binding(tmp_path, elf, generated)
        command.extend(('-I', str(tmp_path), '-Wno-unused-label'))
    subprocess.run(command, check=True, timeout=90)
    subprocess.run([target, *([elf] if elf else [])], check=True, timeout=30)


def test_floor_camera_rejects_changed_source_register_loads(tmp_path):
    units = os.environ.get('AT1_GENERATED')
    elf = os.environ.get('AT1_ELF')
    if not units or not elf:
        pytest.skip('requires raw AT1_GENERATED and AT1_ELF')
    sys.path.insert(0, str(ROOT / 'tools'))
    from instrument_widescreen_units import FLOOR_CAMERA_SITES, floor_camera_transform
    from native_compilation_fixture import assert_raw_mutations_rejected
    mutations = []
    for owner, (entry, tail) in FLOOR_CAMERA_SITES.items():
        before = (Path(units) / owner).read_text()
        floor_camera_transform(before, owner)
        label = f'L_{entry:08X}:\n'
        changed = before.replace(label+'    ld128(', label+'    ld32(', 1)
        assert changed != before
        mutations.append((owner, changed.encode()))
    assert_raw_mutations_rejected(tmp_path, mutations, raw=Path(units), elf=Path(elf))


def test_field_camera_pose_matches_raw_constructor(tmp_path):
    elf, generated = os.environ.get('AT1_ELF'), os.environ.get('AT1_GENERATED')
    if not elf or not generated:
        pytest.skip('requires exact retail AT1_ELF and raw AT1_GENERATED')
    assert hashlib.sha256(Path(elf).read_bytes()).hexdigest() == (
        '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
    units = {}
    for name, digest in PINS.items():
        data = (Path(generated) / name).read_bytes()
        assert hashlib.sha256(data).hexdigest() == digest, name
        units[name] = data.decode()

    def span(name, lo, hi, *, instrumented=None):
        first, last = f'L_{lo:08X}:\n', f'L_{hi:08X}:\n'
        unit = units[name] if instrumented is None else instrumented
        assert unit.count(first) == unit.count(last) == 1
        return first + unit.split(first, 1)[1].split(last, 1)[0]

    # The real field refresh calls the real cross, normalize, inverse,
    # identity and downstream matrix publication. Only the C++ unit names
    # change; no vector operation, grouping, register or charge is replaced.
    math = ''.join(span('unit_0090.cpp', lo, hi) for lo, hi in (
        (0x341cb8, 0x341cd8), (0x341d00, 0x341d40),
        (0x341d88, 0x341e60), (0x341ec0, 0x341ef0), (0x341f68, 0x341f90),
        (0x342278, 0x342328),
    ))
    entries = [(int(entry), label) for entry, label in re.findall(
        r'case (\d+)u: goto (L_[0-9A-F]+);', units['unit_0090.cpp'])
        if label + ':\n' in math]
    assert [entry for entry, _ in entries] == [153, 155, 157, 161, 165, *range(179, 187)]
    dispatch = ''.join(f'case {entry}:goto {label};\n' for entry, label in entries)
    math = math.replace('unit_0090(', 'retail_math(').replace(
        'L_00342308:\n', 'L_00342308:\n    field_camera::publish_look_at(c);\n')
    oracle = ('void retail_math(Cpu &c,unsigned entry,unsigned depth) {switch(entry){' + dispatch +
              'default:std::abort();}\n' + math + '}\n')
    oracle += ('void retail_matrix(Cpu &c,unsigned entry,unsigned) {if(entry!=36)std::abort();\n' +
               span('unit_000B.cpp', 0x12ca6c, 0x12cb10) + '}\n')
    refresh = span('unit_0028.cpp', 0x1a32b0, 0x1a35b0)
    refresh = refresh.replace('unit_0090(', 'retail_math(').replace('unit_000B(', 'retail_matrix(')
    oracle += 'void retail_refresh(Cpu &c,unsigned depth=0) {\n' + refresh + '}\n'

    # Keep both real writers and their target setter, with the production
    # hooks in place at the two continuations seen in the Viola trace.
    sys.path.insert(0, str(ROOT / 'tools'))
    from instrument_scene_units import instrument_field_camera
    field = instrument_field_camera(units['unit_0028.cpp'])
    from native_compilation_fixture import compilation
    product = compilation('resource', raw=Path(generated), elf=Path(elf))
    for first, last in ((0x1a271c, 0x1a27c4), (0x1a3024, 0x1a30d0), (0x1a31a4, 0x1a3264)):
        assert span('unit_0028.cpp', first, last, instrumented=field) == span(
            'unit_0028.cpp', first, last, instrumented=product.files['unit_0028.cpp'].decode())
    for pc in (0x1a271c, 0x1a3024):
        label = f'L_{pc:08X}:\n'
        prefix, body = field.split(label, 1)
        hook, tail = body.split('\n', 1)
        assert hook.startswith('    ps2::field_camera::publish')
        field = (prefix + label + '    observe_field_camera(c, false);\n' + hook +
                 '\n    observe_field_camera(c, true);\n' + tail)
    camera = ''.join(span('unit_0028.cpp', lo, hi, instrumented=field) for lo, hi in (
        (0x1a2060, 0x1a27c4), (0x1a2d40, 0x1a30d0), (0x1a31a4, 0x1a3264),
    ))
    dispatch = ''.join(f'case {entry}:goto L_{pc:08X};\n' for entry, pc in (
        (252, 0x1a2060), (285, 0x1a2d40), (304, 0x1a31a4), (307, 0x1a3228),
    ))
    camera = camera.replace('unit_0028(', 'retail_field_camera(').replace(
        'unit_0090(', 'retail_math(').replace('unit_000B(', 'retail_matrix(').replace(
        'unit_0026(', 'retail_camera_tables(')
    tables = span('unit_0026.cpp', 0x19a100, 0x19a118)
    oracle += ('void retail_camera_tables(Cpu &c,unsigned entry,unsigned) {switch(entry){'
               'case 259:goto L_0019A100;case 260:goto L_0019A10C;default:std::abort();}\n' + tables + '}\n')
    oracle += ('void unit_0027(Cpu &,unsigned,unsigned) {std::abort();}\n'
               'void unit_00B5(Cpu &,unsigned,unsigned) {std::abort();}\n'
               'void retail_field_camera(Cpu &c,unsigned entry,unsigned depth=0) {switch(entry){' +
               dispatch + 'default:std::abort();}\n' + camera + '}\n')
    (tmp_path / 'retail_camera.inc').write_text(oracle)
    target = tmp_path / 'field-camera'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
               '-ffp-contract=off', '-Wall', '-Wextra', '-Werror', '-Wno-unused-label',
               '-fsanitize=undefined', '-fno-sanitize-recover=all',
               '-I', str(tmp_path), '-I', str(ROOT / 'native'), '-I', str(ROOT / 'upstream/runtime/runtime/include'),
               str(ROOT / 'tests/rendering/geometry/field_camera_source_cpu.cpp'), '-o', str(target)]
    subprocess.run(command, check=True, timeout=90)
    result = subprocess.run([str(target), elf], text=True, capture_output=True, timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'raw field camera: 2048 field and 128 battle source poses, exact publication and lifetime guards PASS' in result.stdout
    assert 'raw field focus probe: exact guest matrices, finalized visual endpoints PASS' in result.stdout
