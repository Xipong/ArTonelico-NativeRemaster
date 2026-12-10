"""Exercise the actual callers after deleting the complete physical pool."""
from pathlib import Path
import re

import pytest

from native_compilation_fixture import compilation
from aot_stage import source_block as part
from retail_render_probe import build_probe, check_case, retail_inputs


SPANS = {
    'unit_0000.cpp': ((0x100940, 0x101a50),),
    'unit_0014.cpp': ((0x150948, 0x1509d0),),
    'unit_008B.cpp': ((0x32fc18, None),),
    'unit_008C.cpp': ((0x330000, 0x330100),),
}
CALLERS = {
    'unit_0001.cpp': ((0x107b5c, 0x107b64),),
    'unit_0014.cpp': ((0x1527d0, 0x1527d8), (0x152b7c, 0x152b84), (0x1537e4, 0x15380c),),
    'unit_0015.cpp': ((0x154138, 0x154140),),
    'unit_0020.cpp': ((0x183d30, 0x183d38),),
    'unit_0073.cpp': ((0x2ce754, 0x2ce78c), (0x2cecc8, 0x2cecd0),),
}


@pytest.fixture(scope='module')
def retirement(tmp_path_factory):
    raw, elf = retail_inputs()
    product = compilation(raw=Path(raw), elf=Path(elf))
    folder=tmp_path_factory.mktemp('vram-retirement')
    code=[];callers=[];retired=[]
    for name in sorted(set(SPANS)|set(CALLERS)):
        source=(Path(raw)/name).read_text()
        current=product.files[name].decode()
        for first,last,*_ in SPANS.get(name,()):
            body=part(current,first,last)
            labels=re.findall(r'^L_([0-9A-F]{8}):$',body,re.M)
            method=f'retired_{first:x}'
            code += [f'void {method}(Cpu &c,unsigned pc){{(void)c;switch(pc){{'+''.join(
                f'case 0x{pc}:goto L_{pc};' for pc in labels)+'default:throw std::runtime_error("unexpected retired entry");}',body,'}']
            retired += [(method,int(pc,16)) for pc in labels]
        for first,last,*_ in CALLERS.get(name,()):
            callers.append((first,last))
            for kind,text in [('raw',source),('native',current)]:
                body=part(text,first,last)
                body=re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',r'callee(c,0x\1,\2)',body)
                code += [f'void {kind}_{first:x}(Cpu &c){{constexpr unsigned depth=0;(void)depth;',body,
                         f'L_{last:08X}: c.pc=0x{last:x};return;','}']
    code += ['struct Caller {unsigned first,last;void(*raw)(Cpu&);void(*native)(Cpu&);};',
             'constexpr Caller callers[]={'+','.join(f'{{0x{a:x},0x{b:x},raw_{a:x},native_{a:x}}}' for a,b in callers)+'};',
             'struct Retired {unsigned pc;void(*run)(Cpu&,unsigned);};',
             'constexpr Retired retired[]={'+','.join(f'{{0x{pc:x},{fn}}}' for fn,pc in retired)+'};']
    (folder/'vram_retirement_oracle.inc').write_text('\n'.join(code)+'\n')
    binary=folder/'vram-retirement'
    return build_probe(binary, elf, Path(__file__).with_name('vram_retirement_cpu.cpp'), timeout=90)


@pytest.mark.parametrize('case',['callers','retired','guards'])
def test_vram_retirement(retirement,case):
    check_case(retirement, case)
