"""Retail healing, inventory and crystal equipment effects using private ELF tables."""
import hashlib, json, os, re
from pathlib import Path
from aot_slices import emit_fixture
from native_fixture_build import NativeProgram, run_native
from items_kernel_sources import run_items_kernel
import items_list_sources as old
ROOT=Path(__file__).resolve().parents[1]
SPECS=[('0089',317,0x327d80,0x327dfc),('0089',320,0x327dfc,0x327f84),('008A',17,0x32818c,0x328370),('0075',423,0x2d7768,0x2d77cc),('0076',59,0x2d869c,0x2d8720),('0076',158,0x2d9204,0x2d924c),('0086',305,0x31aba0,0x31aca0),('0021',62,0x18496c,0x1849d4),('0021',64,0x1849d4,0x184a3c),('0021',66,0x184a3c,0x184a64),('0021',103,0x184e40,0x184e70),('0021',115,0x184fc4,0x185120),('0021',235,0x185cf0,0x185d18),('0021',379,0x186cd8,0x186d28),('0021',385,0x186dbc,0x186dec),('0021',386,0x186dec,0x186e24),('0021',474,0x187a88,0x187ae8),('00B5',181,0x3d5f00,0x3d5f58),('00B4',45,0x3d0538,0x3d0588)]
PINS={'0021': '4a4fa3d0d67ee1e32305ae40216462cadc91f31164c2f3fc1853d69a6e728df7', '0075': '5ccd2ee48ae2def110820954b0825725c5b23bd5815b043a6a8c3d7630e4a8a7', '0076': '647b3338f7e5cbd5b35724d94f6a8918eb78fb6788bafc2ef626fe010f5541b9', '0086': 'a01f96a01f9c9c72b3190ca0259fd753d9059cb9c572f6f24606651eed555d4f', '0089': 'd497bc0abc1de089b4ec6e337ab9f34d2282b627f4a893490dd43c7551fd82ff', '008A': '02466e48fb8cfb6b503ef3dadf68cdd314a8e2fb4c848d7a518b6b7bf5ba9bd9', '00B4': 'e90a8f5196ef4a9fc55b873e43c259e0f93a6bc3b00e48009d84a24bd5f40da7', '00B5': '3ead90dc38f8638a12aa3103cb8b037c6192846c8fb460127e1201777e19d518'}

def source_parts():
 raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED']);elf=Path(os.environ['AT1_ELF'])
 assert hashlib.sha256(elf.read_bytes()).hexdigest()=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
 src={u:(raw/f'unit_{u}.cpp').read_text() for u in PINS}
 for u,s in src.items():assert hashlib.sha256(s.encode()).hexdigest()==PINS[u],u
 prefix='#include "fixtures/ee_slice.hpp"\n'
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
 before, after = (ROOT / 'tests/items_original_effects.cpp').read_text().split('// GENERATED BODIES')
 cpp=prefix+declarations+before+dispatchers+bodies+after
 run_items_kernel(cpp, elf, optimization='-O1', owners=())


def test_crystal_equipment(raw_aot, tmp_path):
    spans = [
        # New-game actor, equipment and socket changes, base stats and limits.
        (0x183fb8, 0x183fcc), (0x184068, 0x1840a0), (0x1848cc, 0x184a8c),
        (0x184b14, 0x184cc0), (0x184e40, 0x184e70), (0x185170, 0x1852c0),
        (0x185314, 0x185364), (0x1853cc, 0x185468), (0x185918, 0x185a04),
        (0x185bd0, 0x185d18), (0x186368, 0x186758), (0x186cd8, 0x186d28),
        # Item tables, socket validation, effect selection and inventory.
        (0x2d76f4, 0x2d77cc), (0x2d84b0, 0x2d8560), (0x2d8720, 0x2d87e4),
        (0x2d88ec, 0x2d899c), (0x2d8e3c, 0x2d8fdc), (0x2d9204, 0x2d924c),
        (0x319400, 0x3195b0), (0x31aba0, 0x31aca0), (0x18a94c, 0x18aa0c),
        # Equipment menu comparisons and initial combat stats.
        (0x2c1134, 0x2c1344), (0x2c1454, 0x2c15ac), (0x30d794, 0x30d89c),
        (0x30fa98, 0x30fc38), (0x1d6858, 0x1d6904), (0x1da704, 0x1da744),
        (0x1d73e4, 0x1d759c), (0x1f1d24, 0x1f1e00),
        # GAMEFILE sections, checksum and copies.
        (0x13b494, 0x13b584), (0x13b708, 0x13b85c), (0x13b350, 0x13b380),
        (0x13c7b0, 0x13c804), (0x3d5acc, 0x3d5b7c),
    ]
    emit_fixture(tmp_path / 'installed', {'execute': spans}, namespace='installed',
                 boundary='game_service', modes=('resource',), raw=raw_aot, raw_output=tmp_path / 'stock')
    program = NativeProgram(
        sources=('tests/crystal_equipment.cpp',),
        includes=(tmp_path, 'native', 'upstream/runtime/runtime/include', 'upstream/runtime/engine/include'),
        compiler='g++', flags=('-O1', '-Wno-attributes', '-mavx2'),
    ).build(tmp_path / 'crystals')
    run_native(program, os.environ['AT1_ELF'])
