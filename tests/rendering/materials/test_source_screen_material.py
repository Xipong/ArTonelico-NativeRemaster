"""Execute the retail material/line authors and their native replacement."""
import os
from pathlib import Path
import re

import pytest

from retail_render_probe import build_probe, check_case, load_stage, retail_inputs


def extract(raw, elf, out):
    owner = load_stage('instrument_screen_material_units')
    original = (raw/owner.OWNER).read_text()
    data = elf.read_bytes()
    native = owner.instrument_unit(owner.OWNER, original, data)
    spans = [(first, last) for first, last, name, _ in owner.SPANS if name is not None]
    wrappers = [(0x10e3b4, 0x10e490), (0x10ec9c, 0x10ed5c)]
    before = '\n'.join(owner.block(original, first, last) for first, last in spans+wrappers)
    after = '\n'.join(owner.block(native, first, last) for first, last, *_ in owner.SPANS)
    after += '\n'+'\n'.join(owner.block(native, first, last) for first, last in wrappers)
    callees = sorted(set(re.findall(r'\b(unit_[0-9A-F]{4})\(c,', before)))
    lines = [owner.prefix(data), 'namespace proof {']
    lines += [f'void {name}(ps2::Cpu&,unsigned,unsigned);' for name in callees]
    lines += ['}', 'namespace oracle {using namespace ps2;using namespace proof;']
    for name, body in [('original', before), ('native', after)]:
        labels = re.findall(r'^L_([0-9A-F]{8}):$', body, re.M)
        dispatch = 'switch(pc){'+''.join(f'case 0x{pc}u:goto L_{pc};' for pc in labels)
        dispatch += 'default:throw std::runtime_error("unexpected material source entry");}'
        lines += [f'void {name}(Cpu&c,unsigned pc,[[maybe_unused]]unsigned depth=0){{', dispatch, body, '}']
    lines += ['}', 'namespace proof {unsigned source_pc(unsigned entry){switch(entry){']
    for entry, pc in re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});', original):
        if f'L_{pc}:\n' in before:
            lines += [f'case {entry}u:return 0x{pc}u;']
    lines += ['default:throw std::runtime_error("unexpected material source callee");}}}']
    out.write_text('\n'.join(lines)+'\n')


@pytest.fixture(scope='module')
def material_source(tmp_path_factory):
    raw, elf = retail_inputs()
    directory = tmp_path_factory.mktemp('native-screen-material')
    extract(Path(raw), Path(elf), directory/'source_screen_material_oracle.inc')
    binary = directory/'source-screen-material'
    return build_probe(binary, elf, Path(__file__).with_name('source_screen_material_cpu.cpp'), timeout=90, compiler='c++')


@pytest.mark.parametrize('case', ['materials', 'line', 'order', 'guards', 'wrappers'])
def test_source_screen_material(material_source, case):
    check_case(material_source, case)


def test_reject_changed_material_author(raw_aot):
    owner = load_stage('instrument_screen_material_units')
    raw = (raw_aot/owner.OWNER).read_text()
    data = Path(os.environ['AT1_ELF']).read_bytes()
    part = owner.block(raw, 0x10e490, 0x10e5ec)
    changed = raw.replace(part, part.replace('<< 14;', '<< 15;', 1), 1)
    with pytest.raises(ValueError):
        owner.instrument_unit(owner.OWNER, changed, data)
    native = owner.instrument_unit(owner.OWNER, raw, data)
    with pytest.raises(ValueError):
        owner.instrument_unit(owner.OWNER, native, data)
