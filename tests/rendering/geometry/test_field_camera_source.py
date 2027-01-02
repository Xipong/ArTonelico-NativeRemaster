"""Compare authored camera values with the exact retail constructor and inverse."""
import hashlib
import os
from pathlib import Path
import re

from native_compilation_fixture import assert_raw_mutations_rejected, compilation, planned_sources
from native_fixture_build import NativeProgram, WARNINGS, run_native
from rendering.geometry.geometry_probe import HERE, RUNTIME
from retail_render_probe import retail_inputs
from aot_stage import source_block as block

FLAGS = ('-O2', '-ffp-contract=off', *WARNINGS, '-fsanitize=undefined', '-fno-sanitize-recover=all')
PINS = {
    'unit_0028.cpp': 'f280ae6d2beda795f688485143c4170a254814aa458c5cb9f7b3ae92758dfd5a',
    'unit_0026.cpp': 'f778977458834ef32e5530d072d2c3a4da0b0c0a18bbc4a5fa90769fee89b77e',
    'unit_0090.cpp': 'e16f360d3b543a198621b43c94260e583550931039251e07b4da9930d2a2e206',
    'unit_000B.cpp': 'ddd7f1fef7c54f4657cd7d7d56df9d9ff3142b1f4f408ce4c3d937e7a1e0edf6',
}


def battle_stage_binding(tmp_path, elf_path, generated):
    root = Path(generated)
    battle = (root / 'unit_0033.cpp').read_bytes()
    assert hashlib.sha256(battle).hexdigest() == 'cf1e84ca22c4c752d1273c0e479e368e81619aec11e4d2caacc1defbfb17b8f0'
    battle = battle.decode()
    scene = (root / 'unit_0037.cpp').read_text()
    product = compilation('resource', raw=root, elf=Path(elf_path))
    owned = product.files['unit_0037.cpp'].decode()
    free = product.files['unit_00B6.cpp'].decode()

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
    elf, generated = os.environ.get('AT1_ELF'), os.environ.get('AT1_GENERATED')
    includes = ('native', RUNTIME)
    flags = FLAGS
    if elf and generated:
        battle_stage_binding(tmp_path, elf, generated)
        includes += (tmp_path,)
        flags += ('-Wno-unused-label',)
    program = NativeProgram((HERE / 'field_world_projection_cpu.cpp',), includes, flags,
                            compiler='g++', timeout=90)
    markers = ['typed world matrix matches original composer; per-object basis, stale sample, watcher and cut guards pass']
    if elf:
        markers.append('battle stage decor: 278 retail placements and full author capacity, ordered draws and lifetime PASS')
        markers.append('retail panorama catalog: 70 stage rows, 33 type-50 rosters, 23 complete tiled bands including 3 unordered and 1 multi-row, 2 layered, 2 lapped PASS')
    markers.append('map camera: both banks, immutable display intervals, endpoints, 8 substeps and cuts PASS')
    run_native(program.build(tmp_path / 'field-world-projection'), *((elf,) if elf else ()), expect=markers)


def test_floor_camera_rejects_changed_source_register_loads(tmp_path):
    units, elf = retail_inputs()
    mutations = []
    for owner, entry in (('unit_000C.cpp', 0x1300b4), ('unit_0037.cpp', 0x1ddc88)):
        before = (units / owner).read_text()
        label = f'L_{entry:08X}:\n'
        changed = before.replace(label+'    ld128(', label+'    ld32(', 1)
        assert changed != before
        mutations.append((owner, changed.encode()))
    assert_raw_mutations_rejected(tmp_path, mutations, raw=units, elf=elf)


def test_field_camera_pose_matches_raw_constructor(tmp_path):
    generated, elf = retail_inputs()
    assert hashlib.sha256(elf.read_bytes()).hexdigest() == (
        '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
    units = {}
    for name, digest in PINS.items():
        data = (generated / name).read_bytes()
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
    field = planned_sources(generated, elf, ('resource',))['unit_0028.cpp']
    product = compilation('resource', raw=generated, elf=elf)
    compiled = product.files['unit_0028.cpp'].decode()
    for first, last in ((0x1a271c, 0x1a27c4), (0x1a3024, 0x1a30d0), (0x1a31a4, 0x1a3264)):
        assert span('unit_0028.cpp', first, last, instrumented=field) == span(
            'unit_0028.cpp', first, last, instrumented=compiled)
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
    program = NativeProgram(
        (HERE / 'field_camera_source_cpu.cpp',), (tmp_path, 'native', RUNTIME),
        (*FLAGS, '-Wno-unused-label'), compiler='g++', timeout=90,
    )
    run_native(program.build(tmp_path / 'field-camera'), elf,
               expect=('raw field camera: 2048 field and 128 battle source poses, exact publication and lifetime guards PASS',
                       'raw field focus probe: exact guest matrices, finalized visual endpoints PASS'))
