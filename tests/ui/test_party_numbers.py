"""Original type20/type21 numeric producer packets and scoped transformation."""
from pathlib import Path
import hashlib,os,re,sys,subprocess,shlex,tempfile
ROOT=Path(__file__).resolve().parents[2]
def main():
 sys.path.insert(0,str(ROOT/'tools'));import instrument_widescreen_units as wide
 p=Path(os.environ['AT1_WIDE_GENERATED']);elf=Path(os.environ['AT1_ELF']);wide.elf_binding(elf)
 raw={n:(p/n).read_bytes() for n in wide.COMPOSITION_UNITS};out,_=wide.composition_transform(raw,True)
 s={n:out[f'unit_{n}.cpp'].decode() for n in ('0005','0006')};s['0004']=(p/'unit_0004.cpp').read_text()
 assert hashlib.sha256(s['0004'].encode()).hexdigest()=='a599c27afd01a5eabc99716e2e11cf49e3d927c10f35266489c8acfcec498909'
 for n,h in [('00B4','c330d5456447c87b476a921c1f414b0621e85962a388469b89bc257b5b1ae4ad'),('00B5','ecd4d07c5c8a01d3bd717ef708cbc3f2bd7f4d648d975c25a66d86ecf9fe6d03')]:
  s[n]=(p/f'unit_{n}.cpp').read_text();assert hashlib.sha256(s[n].encode()).hexdigest()==h
 def part(n,a,b):return s[n][s[n].index(f'L_{a:08X}:'):s[n].index(f'L_{b:08X}:')]
 specs=[('rounding','00B4',0x3d25e8,0x3d2680),('decompose','00B5',0x3d4950,0x3d49a8),('fontindex','0004',0x112afc,0x112b9c),('setup','0006',0x1199e4,0x119a54),('wrap','0006',0x119a54,0x119a94),('glyphs','0006',0x119a94,0x11a22c),('width','0006',0x11a22c,0x11a248),('width_inner','0006',0x11a248,0x11a3e0),('right','0006',0x11a870,0x11a91c),('center','0006',0x11a7b8,0x11a870),('draw','0006',0x11b958,0x11baf0),('token','0006',0x11b90c,0x11b958),('character','0006',0x11b744,0x11b8f0),('setfont','0004',0x113700,0x113758),('setscale','0004',0x113758,0x113764),('setcolor','0004',0x113764,0x113784),('descriptor','0005',0x117648,0x117a78)]
 bodies=''
 for name,n,a,b in specs:
  body=part(n,a,b)
  if name=='glyphs':
   for offset,reg in ((72,14),(88,17)):
    value=f'c.r[{reg}].d[0]'
    observer=f'ps2::at1_widescreen::session().party_number_xyz(c, {value})'
    assert body.count('(void)'+observer+';')==1
    body=body.replace('(void)'+observer+';',f'party_layout::observe(c.r[19].w[0]+{offset}, {value}, {observer});')
  if name=='descriptor':body='if(ld16(c.r[21].w[0]+12)==21)goto L_00117864;\n'+body
  labels=re.findall(r'^(L_[A-F0-9]+):',body,re.M)
  body=re.sub(r'if \(t - 0x[0-9A-F]+u < 16384u\).*?\[\[clang::musttail\]\] return dispatch\(c, 0u, depth\);','switch(t){'+''.join(f'case 0x{x[2:]}:goto {x};' for x in labels)+'default:throw std::runtime_error("local dispatch");}',body)
  body=body.replace('[[clang::musttail]] return unit_0006(', 'return unit_0006(')
  bodies+=f'void {name}(Cpu&c,unsigned depth){{\n'+body+'}\n'
 text=(ROOT/'tests/ui/party_numbers.cpp').read_text().replace('// PRODUCERS','#include "party_layout_capture.hpp"\n'+bodies)
 copy='std::memcpy(out.data(),g_ram+buffer,bytes)'
 assert text.count(copy)==1
 text=text.replace(copy,'party_layout::read(out,buffer,bytes,record,value)')
 with tempfile.TemporaryDirectory() as d:
  q=Path(d);(q/'test.cpp').write_text(text);flags=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie'] if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1' else []
  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O1','-g','-Wno-attributes',*flags,'-I'+str(ROOT/'tests'),'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(q/'test.cpp'),str(ROOT/'native/at1_widescreen.cpp'),'-o',str(q/'test')],check=True)
  subprocess.run([str(q/'test'),str(elf)],check=True)


def test_party_numbers(wide_stage):
    main()


if __name__ == '__main__':
    main()
