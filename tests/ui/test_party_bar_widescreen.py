"""Private-input CPU proof for the complete type42 mode-0 party-card bar.
No production transform is enabled by this investigation fixture.
"""
from pathlib import Path
import os, re, hashlib, shlex, subprocess, tempfile, sys
ROOT=Path(__file__).resolve().parents[2]
def main():
 p=Path(os.environ['AT1_WIDE_GENERATED']); elf=Path(os.environ['AT1_ELF'])
 assert hashlib.sha256(elf.read_bytes()).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
 hashes={'0003':'388d3bed0cf590d7bade1a6025fd7628878939064b85e02234017ca4eda6548b','0006':'1455e7f249d701dc09bfd907d0c158a4bf6ecf8fbe7746656a4a887282070934','0008':'a83d52803315076f17d341923b2a6d2c9a44f2e7b81ad9cfee3adc287c77bbdc','0009':'558487100037d16ad62720edff311d2019a7a3d303c5327199f9893178f27818','000D':'014759f42a844b1411b339f67d662afd51b8edc9cee649ff7a67ae793d24497e'}
 s={}
 for n,h in hashes.items():
  data=(p/f'unit_{n}.cpp').read_bytes(); assert hashlib.sha256(data).hexdigest()==h;s[n]=data.decode()
 sys.path.insert(0,str(ROOT/'tools'));import instrument_widescreen_units as wide
 out,_=wide.composition_transform({n:(p/n).read_bytes() for n in wide.COMPOSITION_UNITS},True)
 assert wide.composition_original('unit_0003.cpp',out['unit_0003.cpp'].decode())==s['0003']
 s['0003']=out['unit_0003.cpp'].decode()
 def part(n,a,b):return s[n][s[n].index(f'L_{a:08X}:'):s[n].index(f'L_{b:08X}:')]
 init=s['0008'][s['0008'].index('L_00123F40:'):].rsplit('\n}',2)[0]
 init=init.replace('[[clang::musttail]] return unit_0009(c, 1u, depth);','goto L_00124000;')+part('0009',0x124000,0x1240e0)
 color=s['000D'][s['000D'].index('L_00135474:'):];color=color[:color.index('c.pc = t; return; }')+len('c.pc = t; return; }')]
 parts={'initialize':init,'style':part('0009',0x1240e0,0x1243a4),'update':part('0009',0x1243a4,0x124430),'draw':part('0009',0x124430,0x124484),'bar':part('0009',0x124484,0x1248d0),'solid':part('0003',0x10f6a4,0x10f7e0),'color':color,'descriptor':part('0006',0x118ea0,0x118f84)+'c.pc=0x118f84; return;\n'}
 bodies=''
 for name,body in parts.items():
  # Replace only dispatch machinery, never arithmetic or packet writes.
  labels=re.findall(r'^(L_[A-F0-9]+):',body,re.M)
  body=re.sub(r'if \(t - 0x[0-9A-F]+u < 16384u\).*?\[\[clang::musttail\]\] return dispatch\(c, 0u, depth\);', 'switch(t){'+''.join(f'case 0x{x[2:]}:goto {x};' for x in labels)+'default:throw std::runtime_error("unexpected local dispatch");}',body)
  if name=='solid':
   observer='ps2::at1_widescreen::session().party_bar_xyz(c, c.r[14].d[0])'
   assert body.count('(void)'+observer+';')==2
   body=body.replace('(void)'+observer+';',f'party_layout::observe(c.r[13].w[0]+8, c.r[14].d[0], {observer});')
   body=body.replace('L_0010F6F8:\n','L_0010F6F8:\n observe_solid(c);\n')
  bodies+=f'void {name}(Cpu&c,unsigned depth){{\n'+body+'}\n'
 fixture=(ROOT/'tests/ui/party_bar_widescreen.cpp').read_text().replace('// PRODUCERS','#include "party_layout_capture.hpp"\n'+bodies)
 copy='std::memcpy(packet.data(),g_ram+buffer,bytes)'
 assert fixture.count(copy)==1
 fixture=fixture.replace(copy,'party_layout::read(packet,buffer,bytes,7,current)')
 with tempfile.TemporaryDirectory() as d:
  q=Path(d);(q/'test.cpp').write_text(fixture)
  flags=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie'] if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1' else []
  inc=Path(os.environ.get('AT1_RUNTIME_INCLUDE',ROOT/'upstream/runtime/runtime/include')).resolve()
  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O1','-g','-Wno-attributes',*flags,'-I'+str(ROOT/'tests'),'-I'+str(ROOT/'native'),'-I'+str(inc),str(q/'test.cpp'),str(ROOT/'native/at1_widescreen.cpp'),'-o',str(q/'test')],check=True)
  subprocess.run([str(q/'test'),str(elf)],check=True)


def test_party_bar_widescreen(wide_stage):
    main()


if __name__ == '__main__':
    main()
