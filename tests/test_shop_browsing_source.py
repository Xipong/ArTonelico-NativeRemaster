"""Original Shop list selection and stage transition, isolated RAM only."""
import hashlib, os, re
from pathlib import Path
from items_kernel_sources import run_items_kernel
import items_list_sources as old
ROOT=Path(__file__).resolve().parents[1]
SPECS=[('0077', 2998768, 2998928), ('0077', 3001500, 3001660), ('0079', 3039920, 3039956), ('0010', 1319572, 1319736), ('0010', 1322752, 1322884), ('0010', 1323052, 1323100), ('0007', 1173552, 1175484), ('0007', 1176348, 1176528)]
PINS={'0077': 'b4a04ae91e8bb3f35d5516c8ec7f7aebfc562ddeef2107d0bdf66219446369bf', '0079': '423db5c3224a0269c416b8678de33ea19a8aa0e2dd99e21a7747377c66ab9bf5', '0010': '8d3fb15d364d2484fcfcf9eb6dba2612269f08b4c7e0741c514ba01f3197e8e1', '0007': 'b287b64c75753c1d531fd706fbaec24dc46261b036f03f46facc4c2024458fa5'}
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
