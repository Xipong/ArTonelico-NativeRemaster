"""Link the retail event admission entry and its predicate VM for CPU witnesses."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from aot_slices import block


def save_regions(raw_aot):
    """Retail GAMEFILE serializer, checksum and reader, with an isolated slot buffer."""
    card = (raw_aot / 'unit_000E.cpp').read_text()
    checksum = (raw_aot / 'unit_000F.cpp').read_text()
    memory = (raw_aot / 'unit_00B5.cpp').read_text()

    def host_return(pc, name, body):
        return (name, f'L_{pc:08X}:\n{body}\nc.pc = c.r[31].w[0];\nL_{pc+4:08X}:\n', pc + 4)

    return {
        0x13b494: ('write_save', card, 0x13b584),
        0x13b708: ('read_save', card, 0x13b85c),
        0x13b350: ('section_offset', card, 0x13b380),
        0x13c7b0: ('checksum', checksum, 0x13c804),
        0x3d5acc: ('copy_section', memory, 0x3d5b7c),
        0x100388: host_return(0x100388, 'allocate', 'c.r[2].w[0] = 0x1a00000;'),
        0x143538: host_return(0x143538, 'pre_load', ''),
        0x3d5b7c: host_return(0x3d5b7c, 'clear_buffer',
                              'std::memset(g_ram + c.r[4].w[0], c.r[5].w[0], c.r[6].w[0]);'),
    }


def source(raw_aot, candidate_data=None, extra_regions=None):
    event = (raw_aot / 'unit_0025.cpp').read_text()
    party = (raw_aot / 'unit_0021.cpp').read_text()
    other = (raw_aot / 'unit_0026.cpp').read_text()
    regions = {
        0x1970b8: ('event_admission', event, 0x1971bc),
        0x196fc0: ('event_alternatives', event, 0x1970b8),
        0x196ef4: ('event_conditions', event, 0x196fc0),
        0x1963fc: ('event_condition', candidate_data or event, 0x196ef4),
        0x1963f4: ('extra_condition', candidate_data or event, 0x1963fc),
        0x186c88: ('party_has', party, 0x186cd8),
        0x18618c: ('misha_form', party, 0x1861a8),
        0x1985c8: ('event_valid', other, 0x1985d0),
    }
    if extra_regions:
        regions.update(extra_regions)
    cpp = '#include "at1_campaign_source.hpp"\n#include "fixtures/ee_slice.hpp"\n'
    cpp += 'void unexpected(Cpu&, unsigned) { throw std::runtime_error("unexpected retail service"); }\n'
    cpp += ''.join(f'void {name}(Cpu&, unsigned);\n' for name, _, _ in regions.values())
    for pc, (name, unit, end) in regions.items():
        body = block(unit, pc, end)
        # Calls keep their original register/return-PC and depth behavior.
        body = re.sub(r'unit_[0-9A-F]+\(c, \d+u, depth \+ 1u\)(?=; else \{ c.pc = 0x([0-9A-F]+)u)',
                      lambda m: regions.get(int(m[1], 16), ('unexpected',))[0] + '(c, depth + 1u)', body)
        body = body.replace('return unit_0021(c, 377u, depth);', 'return party_has(c, depth);')
        if name == 'event_condition':
            # Resolve the original jump-table value into the extracted labels.
            labels = re.findall(r'^L_([0-9A-F]{8}):', body, re.M)
            targets = ''.join(f'case 0x{label}: goto L_{label};' for label in labels)
            body, count = re.subn(r'c.pc = t; if \(t - 0x00194000u .*?return dispatch\(c, 0u, depth\);',
                                  'switch (t) {' + targets + '} return unexpected(c, depth);', body)
            assert count == 1
        cpp += f'void {name}(Cpu& c, unsigned depth) {{\n{body}}}\n'
    return cpp + r"""
void load_story_elf(const char* path) {
    ee_fixture::load_retail_payload(path, g_ram);
}
bool admit(unsigned id, unsigned type, unsigned value) {
    Cpu c{};
    c.r[29].w[0] = 0x1800000;
    c.r[31].w[0] = 0x1000100;
    c.r[4].w[0] = id;
    c.r[5].w[0] = type;
    c.r[6].w[0] = value;
    c.budget = 100000;
    event_admission(c, 0);
    check(c.pc == 0x1000100 && c.r[29].w[0] == 0x1800000, "event admission return");
    return c.r[2].w[0] != 0;
}
"""


def run_fixture(tmp_path, cpp, elf):
    program = tmp_path / 'story'
    source_file = tmp_path / 'story.cpp'
    source_file.write_text(cpp)
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-Wno-attributes', '-I' + str(ROOT / 'tests'),
                    '-mavx2', '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/runtime/include'), '-I' + str(ROOT / 'upstream/runtime/core/runtime/include'),
                    str(source_file), '-o', str(program)], check=True, timeout=90)
    subprocess.run([str(program), str(elf)], check=True, timeout=15)
