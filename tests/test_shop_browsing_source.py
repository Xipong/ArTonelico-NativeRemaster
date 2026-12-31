"""Original Shop list selection and stage transition, isolated RAM only."""
import hashlib, os, re
from pathlib import Path
from items_kernel_sources import run_items_kernel
import items_list_sources as old
ROOT=Path(__file__).resolve().parents[1]
SPECS=[('0077', 2998768, 2998928), ('0077', 3001500, 3001660), ('0079', 3039920, 3039956), ('0010', 1319572, 1319736), ('0010', 1322752, 1322884), ('0010', 1323052, 1323100), ('0007', 1173552, 1175484), ('0007', 1176348, 1176528)]
PINS={'0077': '611debd405e97e5607841328800f18e2d09fa73f4da27b011bdef0f1a745d173', '0079': '149159c2bd468fbf7695aaaa2e1206d96e7b9acd9cdd5978be674f36285dcd78', '0010': '4af80ac8b551d8dcaa085c2fdcfc2f48b15c252545be0818b79d86353f7dca81', '0007': 'a7e35d84fc6f3eccc2f523aac20c06242fa34f31c38dd222d53d0fb545faecd4'}
def source_parts():
 elf=Path(os.environ['AT1_ELF']); raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
 assert hashlib.sha256(elf.read_bytes()).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
 src={u:(raw/f'unit_{u}.cpp').read_text() for u in PINS}
 for u,s in src.items():assert hashlib.sha256(s.encode()).hexdigest()==PINS[u],u
 bodies=''.join(old.wrap(f'original_{a:x}',old.part(src[u],a,b)) for u,a,b in SPECS)
 decl=''.join(f'void original_{a:x}(Cpu&,unsigned,unsigned);\n' for u,a,b in SPECS)
 prefix='#include "fixtures/ee_slice.hpp"\n'
 fixture=(ROOT/'tests/shop_browsing_source.cpp').read_text()
 return elf,prefix,decl,fixture,bodies

def test_shop_browsing_source(raw_aot):
 elf,prefix,decl,fixture,bodies=source_parts()
 cpp=prefix+decl+fixture+bodies
 run_items_kernel(cpp, elf, optimization='-O1', owners=())
