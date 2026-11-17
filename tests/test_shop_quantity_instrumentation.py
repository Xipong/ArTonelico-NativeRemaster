"""Pinned numeric operand composition; no broad pad interception."""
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
 def test_numeric_scoped(self):
  source=self.input();result=recipe.transform_unit('unit_0007.cpp',source,desktop_modal=True)
  self.assertEqual(result.count('.shop_quantity_pressed('),6)
  a,b=result.index('L_0011F7E4:'),result.index('L_0011FA80:')
  self.assertNotIn('.shop_quantity_pressed(',result[:a]+result[b:])
  self.assertEqual(result.count('.selector_pressed('),1)
  self.assertEqual(result.count('.shop_quantity_observe('),2)
  with self.assertRaises(ValueError):recipe.transform_unit('unit_0007.cpp',result,desktop_modal=True)
 def test_selector_cancel_scoped(self):
  source=self.input();result=recipe.transform_unit('unit_0007.cpp',source,desktop_modal=True)
  self.assertEqual(result.count('.selector_cancel_pressed('),1)
  a,b=result.index('L_0011E8F0:'),result.index('L_0011E934:')
  self.assertNotIn('.selector_cancel_pressed(',result[:a]+result[b:])
  self.assertIn('c.r[15].d[0] & 16384ull',result[a:b])
  bad=source[:a]+source[a:].replace('& 16384ull','& 8192ull',1)
  with self.assertRaises(ValueError):recipe.transform_unit('unit_0007.cpp',bad,desktop_modal=True)
 def test_source_drift_refused(self):
  source=self.input().replace('c.r[15].d[0] & 32ull','c.r[15].d[0] & 16ull',1)
  with self.assertRaises(ValueError):recipe.transform_unit('unit_0007.cpp',source,desktop_modal=True)
 def test_quantity_draw_scoped(self):
  source=(self.raw/'unit_0082.cpp').read_text();result=recipe.transform_unit('unit_0082.cpp',source,desktop_modal=True)
  self.assertEqual(result.count('.shop_quantity_observe('),2)
  self.assertNotIn('.shop_quantity_pressed(',result)
  with self.assertRaises(ValueError):recipe.transform_unit('unit_0082.cpp',source+' ',desktop_modal=True)
if __name__=='__main__':unittest.main()
