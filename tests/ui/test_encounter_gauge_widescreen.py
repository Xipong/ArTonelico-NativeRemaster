"""Diff the native encounter preparation against the pinned retail AOT and its GIF consumer."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_widescreen_units as wide

# Unmodified auxiliary units not already authenticated by the wide stage.
PINS = {
    '0007': '18d9161be631d24d2bd5c30e5f4937ea8fecb7ace482be49b85b33bfdc1b1ce6',
    '000D': '014759f42a844b1411b339f67d662afd51b8edc9cee649ff7a67ae793d24497e',
    '000F': '1906c1a609a5072574c26a225e2b30d93f13a4026809f4ebe65bd25c52229e85',
}
SPANS = {
    '0005': [(0x1147e8, 0x114a90), (0x1163b0, 0x116420), (0x116588, 0x116690)],
    '0006': [(0x118b58, 0x118b98), (0x118fe4, 0x119088)],
    '0007': [(0x11fc64, 0x11fdd0)],
    '000D': [(0x135474, 0x135644)],
    '000F': [(0x13e17c, 0x13e2bc)],
    '0032': [(0x1cab88, 0x1cae70)],
}


def test_retail_encounter_gauge_packets(tmp_path):
    elf_path, seed_path = os.environ.get('AT1_ELF'), os.environ.get('AT1_WIDE_GENERATED')
    if not elf_path or not seed_path:
        pytest.skip('set AT1_ELF and AT1_WIDE_GENERATED for the pinned private retail ELF/text-stage AOT')
    assert elf_path and seed_path
    elf, seed = Path(elf_path), Path(seed_path)
    wide.elf_binding(elf)
    originals = {name: (seed / name).read_bytes() for name in wide.COMPOSITION_UNITS}
    transformed, _ = wide.composition_transform(originals, True)
    units = {unit: transformed[f'unit_{unit}.cpp'].decode() for unit in ('0005', '0006', '0032')}
    for unit, digest in PINS.items():
        contents = (seed / f'unit_{unit}.cpp').read_bytes()
        assert wide.sha(contents) == digest, f'{unit} AOT drift'
        units[unit] = contents.decode()

    include = ROOT / 'upstream/runtime/runtime/include'
    # No VU in this closure; avoid Clang-specific intrinsics in the GCC ASan build.
    header = (include / 'ps2/generated.hpp').read_text()
    helpers = [next(line for line in header.splitlines() if line.startswith(prefix))
               for prefix in ('inline constexpr std::uint32_t kMaxDepth', 'inline void set32(')]
    fpu_compare, = re.findall(r'inline void fpu_compare\([^\n]+\n[^}]+}', header)
    code = (ROOT / 'tests/ui/encounter_gauge_widescreen.cpp').read_text()
    code += '\nnamespace ps2 {\n' + '\n'.join([*helpers, fpu_compare]) + '\n}\n'
    for unit, name, source in [(unit, 'unit_' + unit, text) for unit, text in units.items()] + [
            ('0032', 'retail_unit_0032', originals[wide.GAUGE_UNIT].decode())]:
        spans = SPANS[unit]
        body = ''.join(source[source.index(f'L_{lo:08X}:\n'):source.index(f'L_{hi:08X}:\n')]
                       + '\nthrow std::runtime_error("slice fallthrough");\n' for lo, hi in spans)
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        entries = [(entry, label) for entry, label in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', source)
                   if label in labels]
        # Preserve resident table loads and selected PCs; only narrow host routing.
        if unit in ('0005', '000D'):
            old, = [line for line in body.splitlines() if f'entries_{unit}' in line]
            new = '    c.pc=c.r[15].w[0]; switch(c.pc) {'
            if unit == '0005':
                new += 'case 0x118b58: return unit_0006(c,43u,depth);'
            else:
                new += ''.join(f'case 0x{label[2:]}: goto {label};' for label in
                               ('L_001354C0', 'L_001354D4', 'L_001354F0', 'L_00135504', 'L_00135520', 'L_00135534'))
            body = body.replace(old, new + 'default: throw std::runtime_error("unselected table edge");}')
        if unit == '0005':
            label = 'L_00116668:\n'
            assert body.count(label)==1
            body=body.replace(label,label+'    fixture_tint_result(c);\n',1)
        if unit == '0006':
            # Observe the live arguments immediately before the retained
            # call; later guest epilogues could hide register drift.
            call = ('    c.budget -= 5;\n'
                    '    { c.r[31].sd[0] = static_cast<std::int32_t>(0x00118B90u);')
            assert body.count(call)==1
            body=body.replace(call,call.replace('    { c.r[31]', '    fixture_type0_args(c);\n    { c.r[31]'),1)
        traps = sorted(set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels)
        if name == 'retail_unit_0032':
            body = body.replace('unit_0032(c,', 'retail_unit_0032(c,')
        code += (f'\nvoid {name}(Cpu &c,unsigned entry,unsigned depth) {{\n switch(entry){{'
                 + ''.join(f'case {entry}u:goto {label};' for entry, label in entries)
                 + f'default:throw std::runtime_error("unselected {unit} entry");}}\n'
                 + body + ''.join(f'{label}:throw std::runtime_error("unselected edge {label}");\n' for label in traps)
                 + '}\n')

    source = tmp_path / 'gauge.cpp'
    source.write_text(code)
    binary = tmp_path / 'gauge-packets'
    cxx = shlex.split(os.environ.get('CXX', 'g++'))
    subprocess.run([*cxx, '-std=c++20', '-O1', '-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-Wno-attributes', '-no-pie', '-I' + str(ROOT / 'native'), '-I' + str(include),
                    str(source), str(ROOT / 'native/at1_widescreen.cpp'),
                    str(ROOT / 'upstream/runtime/runtime/src/at1_encounter_gauge.cpp'), '-o', str(binary)], check=True, timeout=120)
    subprocess.run([str(binary), str(elf)], check=True, timeout=30)
