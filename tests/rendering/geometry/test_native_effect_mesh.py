"""Run actual effect emission continuations and compare retail geometry."""
import hashlib
import re

from aot_slices import entry_pc_function
from native_compilation_fixture import planned_sources
from native_fixture_build import NativeProgram, SANITIZERS, SECTIONS, WARNINGS, run_native
from rendering.geometry.geometry_probe import ASAN, HERE, RUNTIME, original_inputs
import instrument_effect_mesh_units as source


def test_native_effect_mesh(tmp_path):
    folder, elf = original_inputs()
    image=elf.read_bytes()
    assert hashlib.sha256(image).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    old={n:(folder/n).read_text() for n in source.SPANS}
    checked=planned_sources(folder,elf,('texture_readiness',))
    new={n:source.instrument_unit(n,checked[n],image) for n in old}
    units=sorted({n for v in old.values() for n in re.findall(r'\b(unit_[0-9A-F]{4})\(c,',v)})
    code='namespace proof {\n'+''.join(f'void {n}(ps2::Cpu&,unsigned,unsigned);\n' for n in units)+'}\n'
    code+='namespace oracle {using namespace ps2;using namespace proof;\n'
    for role,files in [('retail',old),('native',new)]:
        for name,value in files.items():
            body=''.join(source.part(value,a,b) for a,b,*_ in source.SPANS[name])
            labels=re.findall(r'^L_([0-9A-F]{8}):',body,re.M)
            cases=''.join(f'case 0x{pc}:goto L_{pc};\n' for pc in labels)
            code+=f'void {role}{name[5:9]}(Cpu &c,unsigned depth){{switch(c.pc&~kUnwind){{{cases}default:throw std::runtime_error("unexpected effect mesh continuation");}}\n'+body+'}\n'
    code+='}\nnamespace proof {\n'
    for name in units:
        text=(folder/(name+'.cpp')).read_text()
        code += '\n'.join(entry_pc_function(f'pc_{name}', text, 'throw std::runtime_error("callback entry");'))
        code+=f'void {name}(Cpu &c,unsigned i,unsigned){{callback(c,pc_{name}(i));}}\n'
    code+='}\n'
    (tmp_path/'effect_mesh_authors.inc').write_text(code)
    program = NativeProgram(
        (HERE / 'native_effect_mesh_cpu.cpp',), (tmp_path, 'native', 'tests', RUNTIME),
        ('-O1', '-g', '-ffp-contract=off', *WARNINGS, '-Wno-misleading-indentation',
         '-Wno-unused-label', '-Wno-unused-parameter', *SECTIONS, '-Wl,--gc-sections', *SANITIZERS),
        compiler='g++', timeout=180,
    )
    run_native(program.build(tmp_path / 'effect-mesh-source'), elf, environment=ASAN,
               expect=('PASS effect mesh:',), timeout=90)
