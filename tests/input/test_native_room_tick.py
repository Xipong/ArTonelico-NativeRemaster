import os
from pathlib import Path
import re
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))


def test_native_room_tick_actual_aot(tmp_path):
    aot = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not aot or not elf.is_file():
        pytest.skip('original AT1_GENERATED and AT1_ELF required')

    from game_source_bindings import ElfImage
    import instrument_room_objects as membership
    import instrument_room_tick as tick
    import instrument_room_geometry as geometry
    from instrument_scene_units import block

    files = {name: (Path(aot) / name).read_bytes() for name in tick.SPANS | geometry.SPANS}
    image = ElfImage(elf.read_bytes())
    tick.validate(files, image)
    geometry.validate(files, image)
    units = {name: raw.decode() for name, raw in files.items()}
    installed = {}
    for name, source in units.items():
        if name in membership.SPANS:
            source = membership.instrument_unit(source, name, image)
        if name in tick.SPANS:
            source = tick.instrument_unit(source, name)
        if name in geometry.SPANS:
            source = geometry.instrument_unit(source, name)
        installed[name] = source

    calls = re.compile(
        r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); '
        r'else \{ c.pc = (0x[0-9A-F]+u); return; \}')
    jumps = re.compile(
        r'\{ const std::uint32_t t = c.r\[15\].w\[0\];  c.pc = t; if '
        r'\(t - 0x001B8000u < 16384u\).*?return dispatch\(c, 0u, depth\); \}')
    tables = [{image.u32(base + 4*i) for i in range(11)} for base in (0xA1036C, 0xA10398)]
    output = ''
    for flavor, sources in [('original', units), ('native', installed)]:
        bodies = [block(sources[name], lo, hi) for name, lo, hi in (
            ('unit_002C.cpp', 0x1B0DCC, 0x1B0FC0),
            ('unit_002E.cpp', 0x1BAE6C, 0x1BB2F4),
            ('unit_002E.cpp', 0x1B8EA0, 0x1B907C),
            ('unit_002F.cpp', 0x1BD84C, 0x1BD8DC),
            ('unit_0032.cpp', 0x1C97F4, 0x1C98D0),
            ('unit_0032.cpp', 0x1CB170, 0x1CB1FC),
        )]
        bodies[2] += ('L_001B907C:\n'
                      '    c.pc = ld32(c.r[29].w[0] + 16);\n'
                      '    set32(c.r[29], c.r[29].w[0] + 32); return;\n')
        field_story = (
            ('unit_0030.cpp', 0x1C3710, 0x1C3798, '    c.r[4].d[0] = c.r[16].d[0] + 0ull;'),
            ('unit_0030.cpp', 0x1C3DEC, 0x1C3E4C, '    set32(c.r[15], ld32((c.r[16].w[0] + 164u)));'),
            ('unit_0031.cpp', 0x1C4010, 0x1C41F0, '    c.f[0] = ld32((c.r[18].w[0] + 96u));'),
            ('unit_0031.cpp', 0x1C48B4, 0x1C4944, '    set32(c.r[15], ld32((c.r[16].w[0] + 164u)));'),
        )
        for name, lo, hi, stop in field_story:
            snapshot = block(sources[name], lo, hi)
            bodies.append(snapshot[:snapshot.index(stop)] + '    c.pc = c.r[31].w[0]; return;\n')
        body = '\n'.join(bodies)
        body = calls.sub(r'c.pc = \1; run(c);', body)
        body = body.replace('L_001BAE6C:\n', 'L_001BAE6C:\n    ++fixture::object_entries;\n')
        for targets in tables:
            switch = 'switch (c.r[15].w[0]) { '
            switch += ''.join(f'case {pc:#x}: goto L_{pc:08X}; ' for pc in sorted(targets))
            switch += 'default: throw std::runtime_error("unknown visual author"); }'
            body, count = jumps.subn(switch, body, count=1)
            assert count == 1
        resumes = (0x1B0DCC, 0x1B0DFC, 0x1B0E60, 0x1B0F10, 0x1B0E14, 0x1BAE6C,
                   0x1B8EA0, 0x1B8F18, 0x1BD84C, 0x1C3710, 0x1C3DEC, 0x1C4010, 0x1C4098, 0x1C48B4,
                   0x1C97F4, 0x1CB170, 0x1CB184)
        output += f'namespace {flavor} {{ using namespace ps2; void run(Cpu& c) {{ switch(c.pc) {{\n'
        output += ''.join(f'case {pc:#x}: goto L_{pc:08X};\n' for pc in resumes)
        output += 'default: fixture::source_service(c); return;\n}\n'
        output += body + '}\n}\n'
    (tmp_path / 'room_tick_aot.inc').write_text(output)

    binary = tmp_path / 'room_tick'
    command = [
        os.environ.get('CXX', 'clang++'), '-std=c++20', '-O2', '-g', '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-label', '-ffp-contract=off', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
        '-I' + str(tmp_path), '-I' + str(ROOT / 'native'),
        '-I' + str(ROOT / 'upstream/runtime/runtime/include'),
        '-I' + str(ROOT / 'upstream/runtime/engine/include'),
        str(ROOT / 'tests/input/native_room_tick_cpu.cpp'), '-o', str(binary),
    ]
    build = subprocess.run(command, capture_output=True, text=True, timeout=90)
    assert build.returncode == 0, build.stdout + build.stderr
    result = subprocess.run([str(binary), str(elf)], capture_output=True, text=True, timeout=90)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'room tick PASS' in result.stdout
    print(result.stdout.strip())
