"""Original Buy/Sell root and Yes/No confirmation draw, acknowledgement and input."""
from pathlib import Path
from items_kernel_sources import bind_selector_cancel, DESKTOP_PREAMBLE
import os, hashlib
import test_items_confirmation as source
import items_list_sources as old
ROOT=Path(__file__).resolve().parents[1]


def test_shop_choice_desktop(raw_aot, desktop_kernel):
 prefix,endpoints,bodies=source.source_parts()
 raw=raw_aot;s=(raw/'unit_006F.cpp').read_text();shop=(raw/'unit_0077.cpp').read_text()
 assert hashlib.sha256(shop.encode()).hexdigest()=='b4a04ae91e8bb3f35d5516c8ec7f7aebfc562ddeef2107d0bdf66219446369bf'
 bodies+=old.wrap('category_move_native',old.part((raw/'unit_0007.cpp').read_text(),0x11efbc,0x11f238))
 bodies+=old.wrap('confirm_input',old.part(s,0x2bec40,0x2bec78).replace('L_002BEC40:\n','L_002BEC40:\nps2::at1_desktop_pointer::session().items_observe(c,0x2bec40,ram());\n'))
 bodies+=old.wrap('shop_buy_confirm',old.part(shop,0x2dc770,0x2dc810))+old.wrap('shop_sell_confirm',old.part(shop,0x2dd124,0x2dd1c4))
 root=(raw/'unit_0076.cpp').read_text()
 assert hashlib.sha256(root.encode()).hexdigest()=='647b3338f7e5cbd5b35724d94f6a8918eb78fb6788bafc2ef626fe010f5541b9'
 root_body=root[root.index('L_002DBFD0:'):].rsplit('\n}',2)[0]
 for e,label in ((1,'L_002DC000'),(2,'L_002DC008'),(3,'L_002DC048')):
  root_body=root_body.replace(f'[[clang::musttail]] return unit_0077(c, {e}u, depth);',f'goto {label};')
 root_body+='\n'+old.part(shop,0x2dc000,0x2dc058)
 bodies+=old.wrap('shop_root_input',root_body)

 bodies=bodies.replace('check(confirm.row(ram(),c.r[29].w[0],c.r[21].w[0]),"actual confirm packet chain");','ps2::at1_desktop_pointer::session().recipe_observe(c,ps2::at1_recipe_pointer::Seam::row_rendered,ram());')
 bodies=bodies.replace('check(confirm.finish(ram(),c.r[29].w[0],c.r[16].w[0],shown),"confirm finish");','ps2::at1_desktop_pointer::session().items_observe(c,0x2bee10,ram());')
 bodies=bodies.replace('L_002BEC78:\n','L_002BEC78:\nps2::at1_desktop_pointer::session().items_observe(c,0x2bec78,ram());\n')
 bodies=bodies.replace('set32(c.r[15],fixture_operand);','set32(c.r[15],ps2::at1_desktop_pointer::session().selector_pressed(c,std::span<std::uint8_t>(g_ram,kRamSize),ld32(0xadea30)));')
 bodies=bind_selector_cancel(bodies)
 endpoints='void input_native(Cpu&,unsigned,unsigned);\n'+endpoints.replace('void unit_0007(Cpu &c,unsigned e,unsigned d) {','void unit_0007(Cpu &c,unsigned e,unsigned d) {if(e==135){input_native(c,0,d);return;}')
 endpoints+='\nvoid confirm_input(Cpu&,unsigned,unsigned);void unit_006F(Cpu&c,unsigned e,unsigned d){check(e==274,"confirmation input only, not a transaction initializer");confirm_input(c,0,d);}\n'
 support=(ROOT/'tests/shop_choice_desktop.cpp').read_text()
 cpp=DESKTOP_PREAMBLE+prefix+endpoints+bodies+support
 desktop_kernel(cpp, os.environ['AT1_ELF'], case_args=(('root',), ('confirmation',)))
