"""Compare authored camera values with the exact retail constructor and inverse."""
import hashlib
import os
from pathlib import Path
import re
import shlex
import subprocess

import pytest

ROOT = Path(__file__).resolve().parents[3]
PINS = {
    'unit_0028.cpp': 'abb3d488bd063d72309291d8f13f09873ae90608afe2aa00d7a0e539df4c12c4',
    'unit_0090.cpp': 'e8b4bb0aba3a9eb45fb597e37ed6b7d7a4d648de078ca522cb6974a094a3416f',
    'unit_000B.cpp': 'b0e6a28749830c236883a1c58ee27d0d05a161338bd8b0cb74bc99532aba1aa6',
}


def test_field_world_projection_consumer(tmp_path):
    target = tmp_path / 'field-world-projection'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2',
               '-ffp-contract=off', '-Wall', '-Wextra', '-Werror',
               '-fsanitize=undefined', '-fno-sanitize-recover=all',
               '-I', str(ROOT / 'native'), '-I', str(ROOT / 'upstream/runtime/runtime/include'),
               str(ROOT / 'tests/rendering/geometry/field_world_projection_cpu.cpp'), '-o', str(target)]
    subprocess.run(command, check=True, timeout=90)
    subprocess.run([target], check=True, timeout=30)


def test_floor_camera_retires_only_exact_setup_loads():
    units = os.environ.get('AT1_GENERATED')
    if not units:
        pytest.skip('requires raw AT1_GENERATED')
    import sys
    sys.path.insert(0, str(ROOT / 'tools'))
    from instrument_widescreen_units import FLOOR_CAMERA_SITES, floor_camera_transform
    for owner, (entry, tail) in FLOOR_CAMERA_SITES.items():
        before = (Path(units) / owner).read_text()
        after = floor_camera_transform(before, owner).split('\n', 1)[1]
        label = f'L_{entry:08X}:\n'
        old_head, old_rest = before.split(label, 1)
        new_head, new_rest = after.split(label, 1)
        assert new_head == old_head
        assert new_rest == '    ps2::field_camera::load_floor_basis(c);\n' + old_rest[old_rest.index(tail):]
        with pytest.raises(ValueError, match='floor camera register loads drift'):
            floor_camera_transform(before.replace(
                label+'    ld128(', label+'    ld32(', 1), owner)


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

    def span(name, lo, hi):
        first, last = f'L_{lo:08X}:\n', f'L_{hi:08X}:\n'
        assert units[name].count(first) == units[name].count(last) == 1
        return first + units[name].split(first, 1)[1].split(last, 1)[0]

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
