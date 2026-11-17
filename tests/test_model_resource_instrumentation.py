"""Exact model source seams and production Recipe/Menu ordering; no game build."""
import os, sys, unittest
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import instrument_model_resource_units as model
class ModelInstrumentation(unittest.TestCase):
 def test_private_source_composition(self):
  path=os.environ.get('AT1_MODEL_GENERATED')
  if not path:self.skipTest('private pinned retail AOT required')
  import instrument_recipe_pointer_units as recipe
  import instrument_menu_keyboard_units as menu
  root=Path(path)
  for owner in model.SPANS:
   with self.subTest(owner=owner):
    raw=(root/owner).read_text();current=raw
    if owner=='unit_0077.cpp':current=menu.transform_unit(owner,recipe.transform_unit(owner,current,desktop_modal=True))
    elif owner=='unit_0076.cpp':current=menu.transform_unit(owner,current)
    transformed=model.instrument(current,owner)
    self.assertEqual(model.inverse(transformed,owner),current)
    if model.SITES[owner]:
     with self.assertRaises(ValueError):model.instrument(transformed,owner)
    lo,hi,*_=model.SPANS[owner][0];anchor=f'L_{lo:08X}:\n'
    with self.assertRaises(ValueError):model.instrument(current.replace(anchor,anchor+'    ; // drift\n',1),owner)
    if owner=='unit_0077.cpp':
     hook='    ps2::at1_desktop_pointer::session().menu_keyboard_observe(c, 0x002DD488u, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n'
     with self.assertRaises(ValueError):model.instrument(current.replace(hook,hook+hook),owner)
     with self.assertRaises(ValueError):model.instrument(current.replace(hook,'').replace('L_002DD4F8:\n','L_002DD4F8:\n'+hook),owner)
 def test_delivery_inventory(self):
  build=(ROOT/'tools/build_windows.py').read_text();package=(ROOT/'tools/package_port.py').read_text();profile=(ROOT/'tools/resource_profile.py').read_text()
  for name in ('at1_model_resource.hpp','at1_model_sha256.hpp','at1_model_resource_hooks.hpp'):
   self.assertIn("SLICE_NATIVE_SOURCES['native/"+name+"'] = 'runtime/include/"+name+"'",build)
   self.assertIn(name,package);self.assertIn('native/'+name,profile)
  self.assertIn('tools/instrument_model_resource_units.py',package);self.assertIn('tools/instrument_model_resource_units.py',profile)
if __name__=='__main__':unittest.main()
