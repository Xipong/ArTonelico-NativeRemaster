"""Run the pinned retail dialogue prompt through the production final-XYZ hooks."""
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
from native_compilation_fixture import compilation

PINS = {
    '000F': '1906c1a609a5072574c26a225e2b30d93f13a4026809f4ebe65bd25c52229e85',
    '0010': '1e8d3164c7e3be462823609f080ad5c6e70ba72e552fd7f4049e8a383d5407b7',
}
SPANS = {
    '0005': [(0x1147e8, 0x114a90), (0x1163b0, 0x116420), (0x116588, 0x116690)],
    '0006': [(0x118250, 0x1182e4), (0x11837c, 0x11838c), (0x118fe0, 0x119088)],
    '000F': [(0x13e918, 0x13e954)],
    '0010': [(0x1430e0, 0x14311c)],
}


def test_retail_dialogue_advance_packets(tmp_path, wide_stage):
    elf_path, seed_path = os.environ.get('AT1_ELF'), os.environ.get('AT1_WIDE_GENERATED')
    if not elf_path or not seed_path:
        pytest.skip('set AT1_ELF and AT1_WIDE_GENERATED for the pinned private retail ELF/text-stage AOT')
    assert elf_path and seed_path
    elf, seed = Path(elf_path), Path(seed_path)
    wide.elf_binding(elf)
    originals = {name: (seed / name).read_bytes() for name in wide.COMPOSITION_UNITS}
    transformed, _ = wide.composition_transform(originals, True)
    units = {unit: transformed[f'unit_{unit}.cpp'].decode() for unit in ('0005', '0006')}
    for unit, digest in PINS.items():
        contents = (seed / f'unit_{unit}.cpp').read_bytes()
        admitted=compilation('text',elf=elf)
        original = (admitted.original if unit=='0010' else admitted.files)[f'unit_{unit}.cpp']
        assert wide.sha(original) == digest, f'{unit} AOT drift'
        units[unit] = contents.decode()

    include = ROOT / 'upstream/runtime/runtime/include'
    # The selected paths need no VU intrinsics; preserve the generated helpers.
    header = (include / 'ps2/generated.hpp').read_text()
    helpers = [next(line for line in header.splitlines() if line.startswith(prefix))
               for prefix in ('inline constexpr std::uint32_t kMaxDepth', 'inline void set32(')]
    code = (ROOT / 'tests/ui/dialogue_advance_widescreen.cpp').read_text()
    code += '\nnamespace ps2 {\n' + '\n'.join(helpers) + '\n}\n'
    for unit, text in units.items():
        body = ''.join(text[text.index(f'L_{lo:08X}:\n'):text.index(f'L_{hi:08X}:\n')]
                       + '\nthrow std::runtime_error("slice fallthrough");\n' for lo, hi in SPANS[unit])
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        entries = [(entry, label) for entry, label in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', text)
                   if label in labels]
        if unit == '0005':
            # Resolve the actual resident dispatch-table target; trap every
            # other target rather than simulating branches or packet bytes.
            old, = [line for line in body.splitlines() if 'entries_0005' in line]
            entry, = re.findall(r'case (\d+)u: goto L_00118250;', units['0006'])
            body = body.replace(old, '    c.pc=c.r[15].w[0];\n'
                                f'    if (c.pc==0x118250u) return unit_0006(c,{entry}u,depth);\n'
                                '    throw std::runtime_error("unselected table edge");')
        traps = sorted(set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels)
        code += (f'\nvoid unit_{unit}(Cpu &c,unsigned entry,unsigned depth) {{\n switch(entry){{'
                 + ''.join(f'case {entry}u:goto {label};' for entry, label in entries)
                 + f'default:throw std::runtime_error("unselected {unit} entry");}}\n'
                 + body + ''.join(f'{label}:throw std::runtime_error("unselected edge {label}");\n' for label in traps)
                 + '}\n')

    source, binary = tmp_path / 'advance.cpp', tmp_path / 'advance-packets'
    source.write_text(code)
    cxx = shlex.split(os.environ.get('CXX', 'g++'))
    subprocess.run([*cxx, '-std=c++20', '-iquote', ROOT / 'tests/ui', '-O1', '-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                    '-Wno-attributes', '-no-pie', '-I' + str(ROOT / 'native'), '-I' + str(include),
                    '-I' + str(ROOT/'upstream/runtime/engine/include'),
                    str(source), str(ROOT / 'native/at1_widescreen.cpp'), '-o', str(binary)], check=True, timeout=120)
    subprocess.run([str(binary), str(elf)], check=True, timeout=30)
