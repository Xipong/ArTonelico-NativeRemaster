"""Private-input CPU proof for the complete type42 mode-0 party-card bar.
No production transform is enabled by this investigation fixture.
"""
from pathlib import Path
import os, re, hashlib, sys
ROOT=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(ROOT/'tests'))
from shop_packet_sources import compile_and_run
from ui_source_oracle import wide_features


def main():
 elf=Path(os.environ['AT1_ELF'])
 original,out=wide_features(elf=elf)
 assert hashlib.sha256(elf.read_bytes()).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
 hashes={'0003':'de9c0446a7ef8248af91e088a6525154e4bd4f3165c4e821418668cd17a03b7f','0006':'50f1c8964fec9d215e70db8902eec60b4cb158f1274461fe0b610c40b1a599f3','0008':'18fa3a66c61d46d842b3ff21275203371dbf7dafe9a5b08e617ded584f932b0b','0009':'c91b39f05a9f49530899587001dddc74448b17e3b510d7377dcfd994f293cecd','000D':'d3e7c27edc5a2f3bec30ecd560cd69331755f2ed29e75df22ff87bbf258cd6bd'}
 s={}
 for n,h in hashes.items():
  data=original[f'unit_{n}.cpp']; assert hashlib.sha256(data).hexdigest()==h;s[n]=data.decode()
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
   assert body.count(observer+';')==2
   body=body.replace(observer+';',f'packet_layout::observe(c.r[13].w[0]+8, c.r[14].d[0], {observer});')
   body=body.replace('L_0010F6F8:\n','L_0010F6F8:\n observe_solid(c);\n')
  bodies+=f'void {name}(Cpu&c,unsigned depth){{\n'+body+'}\n'
 fixture=(ROOT/'tests/ui/party_bar_widescreen.cpp').read_text().replace('// PRODUCERS',bodies)
 compile_and_run(fixture, elf, runtime_include=os.environ.get('AT1_RUNTIME_INCLUDE'))


def test_party_bar_widescreen(wide_stage):
    main()


if __name__ == '__main__':
    main()
