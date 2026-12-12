"""Original Shop list selection and stage transition, isolated RAM only."""
import hashlib, os, re
from pathlib import Path
from items_kernel_sources import run_items_kernel
import items_list_sources as old
ROOT=Path(__file__).resolve().parents[1]
SPECS=[('0077', 2998768, 2998928), ('0077', 3001500, 3001660), ('0079', 3039920, 3039956), ('0010', 1319572, 1319736), ('0010', 1322752, 1322884), ('0010', 1323052, 1323100), ('0007', 1173552, 1175484), ('0007', 1176348, 1176528)]
PINS={'0077': '01e6cb2a9ea9fd9260b0d2315f16e55050a36f4854454a0ec9094c1e455ecaf2', '0079': 'efb45c9d147e275110571f36f780827c6089e5ea87b84307622e1ca1c4a3fb56', '0010': '634abf9c0b1ce179dc84736c1c1f9a7dcaf2262cb73a351585023e70f1450c61', '0007': '6a42f9f9c206a73db10d302a24e70ab19ee553dd023444a0017cd3f0ad514dcc'}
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

def test_shop_browsing_source(raw_aot):
 elf,prefix,decl,fixture,bodies=source_parts()
 cpp=prefix+decl+fixture+bodies
 run_items_kernel(cpp, elf, optimization='-O1', owners=())
