"""Isolated original healing and inventory arithmetic using private retail ELF tables."""
import hashlib, json, os, re
from pathlib import Path
from items_kernel_sources import run_items_kernel
import items_list_sources as old
ROOT=Path(__file__).resolve().parents[1]
SPECS=[('0089',317,0x327d80,0x327dfc),('0089',320,0x327dfc,0x327f84),('008A',17,0x32818c,0x328370),('0075',423,0x2d7768,0x2d77cc),('0076',59,0x2d869c,0x2d8720),('0076',158,0x2d9204,0x2d924c),('0086',305,0x31aba0,0x31aca0),('0021',62,0x18496c,0x1849d4),('0021',64,0x1849d4,0x184a3c),('0021',66,0x184a3c,0x184a64),('0021',103,0x184e40,0x184e70),('0021',115,0x184fc4,0x185120),('0021',235,0x185cf0,0x185d18),('0021',379,0x186cd8,0x186d28),('0021',385,0x186dbc,0x186dec),('0021',386,0x186dec,0x186e24),('0021',474,0x187a88,0x187ae8),('00B5',181,0x3d5f00,0x3d5f58),('00B4',45,0x3d0538,0x3d0588)]
PINS={'0021': '60b32b5003048c0cddd5be79cbb170420e8e5f69e8bebd994d62fcf816e3146c', '0075': '5c97887a357af4fa91751d160db733100a556baea15117f2da4d6d87122c3cf6', '0076': '4483de60ca6e2f066348a5b295d00f4602796e6f2ad4bf40b9377fe429836b4c', '0086': '95df26229bfa8e17f3ae639fdcd16c299eaafdfb666c463250014e2a247074a9', '0089': 'fb6d71edc293075149fef1066eccac6ffcb74c627d3f100fde769a85c3a49a49', '008A': 'cd859e252c945a2e8abea3770454e007020b05dea1b6b4a69808e63cb71794af', '00B4': 'c37faa401c5d0f542c4197fb21b19a8483bc2ce76434e1bac1560cdbda463d29', '00B5': '6bef3e2f4b676fa80efca96b5f74b3e28807bd76c304d621a7b8cb14d9e48073'}

def source_parts():
 raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED']);elf=Path(os.environ['AT1_ELF'])
 assert hashlib.sha256(elf.read_bytes()).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
 src={u:(raw/f'unit_{u}.cpp').read_text() for u in PINS}
 for u,s in src.items():assert hashlib.sha256(s.encode()).hexdigest()==PINS[u],u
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

def test_items_original_effects(raw_aot):
 elf=Path(os.environ['AT1_ELF'])
 prefix,declarations,dispatchers,bodies=source_parts()
 cpp=prefix+declarations+(ROOT/'tests/items_original_effects.cpp').read_text().split('// GENERATED BODIES')[0]+dispatchers+bodies+(ROOT/'tests/items_original_effects.cpp').read_text().split('// GENERATED BODIES')[1]
 run_items_kernel(cpp, elf, optimization='-O1', owners=())
