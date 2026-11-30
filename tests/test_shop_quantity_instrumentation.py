"""Numeric producer admission; actual input/draw actions run in the desktop suite."""
import os,sys,unittest
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_pointer_units as pointer
import instrument_recipe_pointer_units as recipe
class QuantityInstrumentation(unittest.TestCase):
 def setUp(self):
  self.raw=Path(os.environ['AT1_SYSTEM_MENU_GENERATED'])
  recipe.elf_binding(Path(os.environ['AT1_ELF']))
 def input(self):
  raw=(self.raw/'unit_0007.cpp').read_text()
  replacement=f'    set32(c.r[15], {pointer.DESKTOP_SESSION}.selector_pressed(c, {pointer.MUTABLE_RAM}, ld32((c.r[15].w[0] - 5584u))));\n'
  return pointer.DESKTOP_INCLUDE+raw.replace(pointer.READ_PREFIX+pointer.READ+pointer.AND,pointer.READ_PREFIX+replacement+pointer.AND,1)
 def test_numeric_transform_authenticates_its_complete_predecessor(self):
  source=self.input();result=recipe.transform_unit('unit_0007.cpp',source,desktop_modal=True)
  self.assertEqual(recipe.desktop_selector_original(result),(self.raw/'unit_0007.cpp').read_text())
  with self.assertRaises(ValueError):recipe.transform_unit('unit_0007.cpp',result,desktop_modal=True)
 def test_foreign_numeric_and_cancel_operands_are_refused(self):
  source=self.input()
  for old,new in (('& 16384ull','& 8192ull'),('& 32ull','& 16ull')):
   bad=source.replace(old,new,1)
   self.assertNotEqual(bad,source)
   with self.subTest(operand=old),self.assertRaises(ValueError):
    recipe.transform_unit('unit_0007.cpp',bad,desktop_modal=True)
 def test_quantity_draw_refuses_reapplication_and_source_drift(self):
  source=(self.raw/'unit_0082.cpp').read_text()
  result=recipe.transform_unit('unit_0082.cpp',source,desktop_modal=True)
  # Executed numeric/draw/ACK behavior is covered by test_shop_quantity_desktop.
  for bad in (result,source+' '):
   with self.assertRaises(ValueError):recipe.transform_unit('unit_0082.cpp',bad,desktop_modal=True)
if __name__=='__main__':unittest.main()
