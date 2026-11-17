"""Exact source target hooks and reversible Menu keyboard composition."""
import os,sys,unittest
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_recipe_pointer_units as recipe
import instrument_menu_keyboard_units as menu
class TargetInstrumentation(unittest.TestCase):
 def test_exact_target_source_hooks(self):
  raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
  for name,sites in recipe.TARGET_SITES.items():
   text=(raw/name).read_text();out=recipe.transform_unit(name,text,desktop_modal=True)
   self.assertEqual(out.count('.items_target_observe('),len(sites))
   for pc in sites:self.assertIn(f'L_{pc:08X}:\n    ps2::at1_desktop_pointer::session().items_target_observe(c, 0x{pc:x}u,',out)
   for bad in (text+'\n',out,text.replace(f'L_{sites[0]:08X}:',f'L_{sites[0]+4:08X}:')):
    with self.assertRaises(ValueError):recipe.transform_unit(name,bad,desktop_modal=True)
 def test_menu_replays_complete_target_predecessor(self):
  raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED']);text=(raw/'unit_0070.cpp').read_text();out=recipe.transform_unit('unit_0070.cpp',text,desktop_modal=True)
  self.assertEqual(menu.original_unit('unit_0070.cpp',out),text)
  composed=menu.transform_unit('unit_0070.cpp',out)
  self.assertEqual(composed.count('.items_target_observe('),4)
  self.assertEqual(composed.count('.menu_keyboard_observe('),len(menu.SITES['unit_0070.cpp']))
  for bad in (out.replace('0x2c20ccu','0x2c20d0u'),out.replace('items_target_observe','items_observe',1),out+'\n'):
   with self.assertRaises(ValueError):menu.transform_unit('unit_0070.cpp',bad)
 def test_full_elf_instruction_binding(self):
  self.assertEqual(recipe.elf_binding(os.environ['AT1_ELF'])['sha256'],recipe.ELF_SHA256)
if __name__=='__main__':unittest.main()
