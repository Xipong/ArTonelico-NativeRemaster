"""Root title and its background pass, through pinned retail AOT to GIF packets."""
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_widescreen_units as wide
import instrument_text_units as text

AUX_UNITS = {
    '0004': 'a599c27afd01a5eabc99716e2e11cf49e3d927c10f35266489c8acfcec498909',
    '0007': '18d9161be631d24d2bd5c30e5f4937ea8fecb7ace482be49b85b33bfdc1b1ce6',
    '0074': '6cf57055e9119af872152248504048c804aceef1751639967303c62beab678ab',
}


def test_title_packets(tmp_path):
    elf_path = os.environ.get('AT1_ELF') or os.environ.get('AT1_RETAIL_ELF')
    wide_input = os.environ.get('AT1_WIDE_GENERATED')
    aot_path = wide_input or os.environ.get('AT1_GENERATED')
    if not elf_path or not aot_path:
        pytest.skip('set AT1_ELF and AT1_WIDE_GENERATED (or pinned AT1_GENERATED) for retail title AOT')
    assert elf_path and aot_path
    elf, aot = Path(elf_path), Path(aot_path)
    wide.elf_binding(elf)
    if not wide_input:
        text_stage = tmp_path / 'text-stage'
        text.instrument(aot, text_stage, elf, text.snapshot(aot, elf))
        aot = text_stage
    for u, digest in AUX_UNITS.items():
        assert wide.sha((aot / f'unit_{u}.cpp').read_bytes()) == digest
    transformed, _ = wide.composition_transform(
        {n: (aot / n).read_bytes() for n in wide.COMPOSITION_UNITS}, True)
    src = {u: (transformed[f'unit_{u}.cpp'].decode() if f'unit_{u}.cpp' in transformed
               else (aot / f'unit_{u}.cpp').read_text()) for u in ('0004', '0005', '0006', '0007', '0074')}

    def part(u, lo, hi):
        s = src[u]
        return s[s.index(f'L_{lo:08X}:\n'):s.index(f'L_{hi:08X}:\n')]

    def wrap(u, spans, extra='', transform=lambda b: b):
        assert all(lo < hi for lo, hi in spans)
        # Omitted edges and fallthroughs trap; retain real entry indices and
        # continuations for all internal calls, including the final XYZ stores.
        body = transform(''.join(part(u, lo, hi) + 'throw std::runtime_error("slice fallthrough");\n'
                                 for lo, hi in spans))
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        entries = [(i, l) for i, l in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', src[u]) if l in labels]
        traps = sorted(set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels)
        return (f'void unit_{u}(Cpu &c,unsigned entry,unsigned depth) {{\n'
                f'{extra}\nswitch(entry){{'
                + ''.join(f'case {i}u:goto {l};' for i, l in entries)
                + f'default:throw std::runtime_error("unselected {u} entry " + std::to_string(entry));}}\n'
                + body + ''.join(f'{l}:throw std::runtime_error("unselected edge {l}");\n' for l in traps) + '}\n')

    def dispatch_type_zero(body):
        # Preserve the retail RAM jump-table read and the selected PC. Only
        # kind 0 is implemented in this title slice; never fake the draw.
        line, = [line for line in body.splitlines() if 'entries_0005' in line]
        return body.replace(line, 'c.pc=c.r[15].w[0]; if(c.pc!=0x118b58) throw std::runtime_error("not type 0");'
                            'return unit_0006(c,1000,depth);', 1)

    # This closure uses no VU instructions; avoid importing Clang-specific VU
    # intrinsics so it can also use the current GCC sanitizer runtime.
    include = ROOT / 'upstream/runtime/runtime/include'
    header = (include / 'ps2/generated.hpp').read_text()
    helpers = '\n'.join(next(line for line in header.splitlines() if line.startswith(prefix))
                        for prefix in ('inline constexpr std::uint32_t kMaxDepth', 'inline void set32(',
                                       'bool preempt(', 'void breakpoint('))
    code = ('#include "at1_battle_hud.hpp"\n#include "at1_widescreen.hpp"\n#include "ps2/fpu.hpp"\n#include "ps2/memory.hpp"\n'
            '#include "ps2/mmi.hpp"\n#include <stdexcept>\nusing namespace ps2;\n'
            'void observe_title_paint(Cpu &);\nnamespace ps2 {\n' + helpers + '\n}\n')
    code += ''.join(f'void unit_{u}(Cpu&, unsigned, unsigned);\n'
                    for u in ('0001', '0003', '0004', '0005', '0006', '0007', '000D', '000E', '000F', '0074'))
    code += wrap('0004', [(0x1138b4, 0x113900)])
    def observe_completed_sprite(body):
        body = dispatch_type_zero(body)
        # Keep the instrumented XY observations. The retail comparison still
        # executes the packet author and omits the retired transport hooks.
        body, retired_stores = re.subn(r'^    ps2::at1_widescreen::session\(\)\.hud_panel_store\([^\n]*\n',
                                      '', body, flags=re.M)
        assert retired_stores == 2
        for retired in (
            '    if (ps2::at1_widescreen::session().emit_encounter_packet_tail(c)) goto L_00114A04;\n',
            '    ps2::at1_widescreen::session().portrait_packet_store(c, 0u);\n',
            '    ps2::at1_battle_hud::record_party_sprite(c,false);\n',
        ):
            assert body.count(retired) == 1
            body = body.replace(retired, '')
        edge = 'L_00114A04:\n'
        assert body.count(edge) == 1
        return body.replace(edge, edge + '    observe_title_paint(c);\n')

    code += wrap('0005', [(0x1147e8, 0x114a90), (0x1163b0, 0x116420), (0x1164b8, 0x116510),
                          (0x116588, 0x116690)],
                 transform=observe_completed_sprite)
    code += wrap('0006', [(0x118b58, 0x118b98), (0x118fe4, 0x119088)], 'if(entry==1000)goto L_00118B58;')
    code += wrap('0007', [(0x11e34c, 0x11e3ac), (0x11e3d4, 0x11e504), (0x11f31c, 0x11f540)])
    code += wrap('0074', [(0x2d3464, 0x2d35ac), (0x2d36f4, 0x2d379c), (0x2d3a48, 0x2d3bec)])
    source = tmp_path / 'title-aot.cpp'
    source.write_text(code + (ROOT / 'tests/rendering/geometry/widescreen_title_cpu.cpp').read_text())
    exe = tmp_path / 'title-consumer'
    cxx = os.environ.get('CXX') or shutil.which('g++') or shutil.which('clang++')
    assert cxx, 'C++20 compiler required'
    subprocess.run([*shlex.split(cxx), '-std=c++20', '-O1', '-g', '-Wno-attributes', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-no-pie', '-I' + str(ROOT / 'native'),
                    '-I' + str(include), '-I' + str(ROOT / 'upstream/runtime/engine/include'), str(source),
                    str(ROOT / 'native/at1_widescreen.cpp'),
                    '-o', str(exe)], check=True, timeout=120)
    subprocess.run([str(exe), str(elf)], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
