"""Isolated original healing and inventory arithmetic using private retail ELF tables."""
import hashlib,json,os,re,shlex,subprocess,tempfile
from pathlib import Path
import test_native_items_pointer as old
ROOT=Path(__file__).resolve().parents[1]
SPECS=[('0089',317,0x327d80,0x327dfc),('0089',320,0x327dfc,0x327f84),('008A',17,0x32818c,0x328370),('0075',423,0x2d7768,0x2d77cc),('0076',59,0x2d869c,0x2d8720),('0076',158,0x2d9204,0x2d924c),('0086',305,0x31aba0,0x31aca0),('0021',62,0x18496c,0x1849d4),('0021',64,0x1849d4,0x184a3c),('0021',66,0x184a3c,0x184a64),('0021',103,0x184e40,0x184e70),('0021',115,0x184fc4,0x185120),('0021',235,0x185cf0,0x185d18),('0021',379,0x186cd8,0x186d28),('0021',385,0x186dbc,0x186dec),('0021',386,0x186dec,0x186e24),('0021',474,0x187a88,0x187ae8),('00B5',181,0x3d5f00,0x3d5f58),('00B4',45,0x3d0538,0x3d0588)]
PINS={'0021': 'cfccae6503390cba72ea4543791fa73c379da38b6024ef5c5b60bd6f0328e57a', '0075': '864668269284fe1ff103b2bfacbf6dcb7b8511442f4fd1400062add87e5547a6', '0076': 'e6fcd509a0452f2a97b1c2d73704d08e1588a2e245c1b7fbf98180b276c4eea4', '0086': '025e5298d85a08606cf6e3f0328bbfc9ef2f48b95f00904ab1bab966055b3006', '0089': '519e48630eaf481d8536a072e679fe01e5de54e0cd8df117aa2d137eb8cbfb17', '008A': '63b457cd709320491467f222e4b1a3130e812852436750a6e15ec3606f480b0d', '00B4': 'c330d5456447c87b476a921c1f414b0621e85962a388469b89bc257b5b1ae4ad', '00B5': 'ecd4d07c5c8a01d3bd717ef708cbc3f2bd7f4d648d975c25a66d86ecf9fe6d03'}

def source_parts(transform=None):
 raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED']);elf=Path(os.environ['AT1_ELF'])
 assert hashlib.sha256(elf.read_bytes()).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
 src={u:(raw/f'unit_{u}.cpp').read_text() for u in PINS}
 for u,s in src.items():assert hashlib.sha256(s.encode()).hexdigest()==PINS[u],u
 if transform is not None:
  src={u:transform(f'unit_{u}.cpp',s) for u,s in src.items()}
 prefix=(ROOT/'tests/items_pointer_fixture.cpp').read_text().split('constexpr unsigned R=')[0]
 declarations=''.join(f'void original_{a:x}(Cpu&,unsigned,unsigned);\n' for u,e,a,b in SPECS)
 dispatchers=''
 for u in sorted(src):
  dispatchers+=f'void unit_{u}(Cpu&c,unsigned e,unsigned d){{switch(e){{'
  for uu,e,a,b in SPECS:
   if uu==u:dispatchers+=f'case {e}:return original_{a:x}(c,0,d);'
  dispatchers+='default:throw std::runtime_error("unselected effect endpoint");}}\n'
 bodies=''
 for u,e,a,b in SPECS:
  body=old.part(src[u],a,b)
  # Preserve the actual RAM jump-table target; only replace generated unit dispatch.
  labels=re.findall(r'^(L_[0-9A-F]+):',body,re.M)
  computed=r'\{ const std::uint32_t t = c.r\[15\].w\[0\];  c.pc = t; if \(t - .*?\[\[clang::musttail\]\] return dispatch\(c, 0u, depth\); \}'
  branch='{const auto t=c.r[15].w[0];c.pc=t;'+''.join(f'if(t==0x{l[2:]}u)goto {l};' for l in labels)+'throw std::runtime_error("unselected effect jump-table target");}'
  body=re.sub(computed,lambda _:branch,body)
  bodies+=old.wrap(f'original_{a:x}',body)
 return prefix,declarations,dispatchers,bodies

def main():
 elf=Path(os.environ['AT1_ELF'])
 prefix,declarations,dispatchers,bodies=source_parts()
 cpp=prefix+declarations+(ROOT/'tests/items_original_effects.cpp').read_text().split('// GENERATED BODIES')[0]+dispatchers+bodies+(ROOT/'tests/items_original_effects.cpp').read_text().split('// GENERATED BODIES')[1]
 with tempfile.TemporaryDirectory() as d:
  d=Path(d);p=d/'effects.cpp';p.write_text(cpp);exe=d/'effects'
  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O1','-g','-Wno-attributes','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(p),'-o',str(exe)],check=True,timeout=180)
  subprocess.run([str(exe),str(elf)],check=True,timeout=30)

def test_items_original_effects(raw_aot):
    main()


if __name__=='__main__':main()
