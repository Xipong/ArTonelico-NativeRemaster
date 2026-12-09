"""Exercise the actual callers after deleting the complete physical pool."""
from pathlib import Path
import re

import pytest

from retail_render_probe import build_probe, check_case, load_stage, retail_inputs


@pytest.fixture(scope='module')
def retirement(tmp_path_factory):
    raw, elf = retail_inputs()
    stage = load_stage('instrument_vram_retirement_units')
    folder=tmp_path_factory.mktemp('vram-retirement')
    code=[];callers=[];retired=[]
    for name in sorted(set(stage.SPANS)|set(stage.CALLERS)):
        source=(Path(raw)/name).read_text()
        current=stage.instrument_unit(name,source,Path(elf).read_bytes())
        for first,last,*_ in stage.SPANS.get(name,()):
            body=stage.part(current,first,last)
            labels=re.findall(r'^L_([0-9A-F]{8}):$',body,re.M)
            method=f'retired_{first:x}'
            code += [f'void {method}(Cpu &c,unsigned pc){{(void)c;switch(pc){{'+''.join(
                f'case 0x{pc}:goto L_{pc};' for pc in labels)+'default:throw std::runtime_error("unexpected retired entry");}',body,'}']
            retired += [(method,int(pc,16)) for pc in labels]
        for first,last,*_ in stage.CALLERS.get(name,()):
            callers.append((first,last))
            for kind,text in [('raw',source),('native',current)]:
                body=stage.part(text,first,last)
                body=re.sub(r'unit_(\w+)\(c, (\d+)u, depth \+ 1u\)',r'callee(c,0x\1,\2)',body)
                code += [f'void {kind}_{first:x}(Cpu &c){{constexpr unsigned depth=0;(void)depth;',body,
                         f'c.pc=0x{last:x};return;','}']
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
