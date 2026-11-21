"""Original Shop list selection and stage transition, isolated RAM only."""
import hashlib,os,re,shlex,subprocess,tempfile
from pathlib import Path
import test_native_items_pointer as old
ROOT=Path(__file__).resolve().parents[1]
SPECS=[('0077', 2998768, 2998928), ('0077', 3001500, 3001660), ('0079', 3039920, 3039956), ('0010', 1319572, 1319736), ('0010', 1322752, 1322884), ('0010', 1323052, 1323100), ('0007', 1173552, 1175484), ('0007', 1176348, 1176528)]
PINS={'0077': 'd70673137ea00cf15e4cd9c39f582ccc75d0916e9723a26d8c92912cae5d8288', '0079': 'e53e46665e2bb88e108adc6843139661d6957027c71cee98f68e763286fd5605', '0010': '1e8d3164c7e3be462823609f080ad5c6e70ba72e552fd7f4049e8a383d5407b7', '0007': '18d9161be631d24d2bd5c30e5f4937ea8fecb7ace482be49b85b33bfdc1b1ce6'}
def source_parts():
 elf=Path(os.environ['AT1_ELF']); raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
 assert hashlib.sha256(elf.read_bytes()).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
 src={u:(raw/f'unit_{u}.cpp').read_text() for u in PINS}
 for u,s in src.items():assert hashlib.sha256(s.encode()).hexdigest()==PINS[u],u
 bodies=''.join(old.wrap(f'original_{a:x}',old.part(src[u],a,b)) for u,a,b in SPECS)
 decl=''.join(f'void original_{a:x}(Cpu&,unsigned,unsigned);\n' for u,a,b in SPECS)
 prefix=(ROOT/'tests/items_pointer_fixture.cpp').read_text().split('constexpr unsigned R=')[0]
 fixture=(ROOT/'tests/shop_browsing_source.cpp').read_text()
 return elf,prefix,decl,fixture,bodies

def main():
 elf,prefix,decl,fixture,bodies=source_parts()
 cpp=prefix+decl+fixture+bodies
 with tempfile.TemporaryDirectory() as td:
  td=Path(td);p=td/'shop.cpp';p.write_text(cpp);exe=td/'shop'
  subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O1','-g','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(p),'-o',str(exe)],check=True,timeout=180)
  subprocess.run([str(exe),str(elf)],check=True,timeout=30)


def test_shop_browsing_source(raw_aot):
    main()


if __name__=='__main__': main()
