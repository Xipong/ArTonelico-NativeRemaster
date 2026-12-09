"""CPU fixture for source-bound Items list; exact original consumers, no game."""
from pathlib import Path
import os,shlex,tempfile,subprocess,unittest,sys
ROOT=Path(__file__).resolve().parents[1]
from items_list_sources import original_list_bodies

class Items(unittest.TestCase):
 def test_exact_items_instrumentation(self):
    from native_compilation_fixture import compilation
    import instrument_recipe_pointer_units as instrument
    product = compilation('recipe_pointer')
    source = product.files['unit_0071.cpp'].decode()
    for pc in instrument.ITEM_SITES['unit_0071.cpp']:
        self.assertIn(f'L_{pc:08X}:\n    ps2::at1_desktop_pointer::session().items_observe(c, 0x{pc:x}u,', source)
    with tempfile.TemporaryDirectory() as directory:
        output = Path(directory) / 'items'
        product.write(output)
        from native_compilation import compile_native_sources
        with self.assertRaisesRegex(ValueError, 'raw translation'):
            compile_native_sources(output, Path(os.environ['AT1_ELF']), ROOT / 'upstream/runtime')

 def test_original_list_consumers(self):
    elf=Path(os.environ.get('AT1_ELF','game-data/boot.elf'));generated=Path(os.environ.get('AT1_SYSTEM_MENU_GENERATED', os.environ.get('AT1_GENERATED', 'missing')))
    if not elf.is_file() or not generated.is_dir():self.skipTest('exact private ELF/AOT required')
    bodies = original_list_bodies(elf, generated)
    with tempfile.TemporaryDirectory() as d:
      folder=Path(d);harness=folder/'items.cpp';binary=folder/'items'
      harness.write_text((ROOT/'tests/items_pointer_fixture.cpp').read_text()+(ROOT/'tests/items_source_endpoints.hpp').read_text()+bodies)
      flags=['-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie'] if os.environ.get('AT1_SYSTEM_MENU_SANITIZE')=='1' else []
      subprocess.run([*shlex.split(os.environ.get('CXX','g++ -mavx2')),'-std=c++20','-O1','-g','-ffunction-sections','-fdata-sections','-Wl,--gc-sections',*flags,'-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/runtime/include'),str(ROOT/'native/at1_items_pointer.cpp'),str(harness),'-o',str(binary)],check=True,timeout=120)
      subprocess.run([str(binary),str(elf)],check=True,timeout=30)
if __name__=='__main__':unittest.main()

