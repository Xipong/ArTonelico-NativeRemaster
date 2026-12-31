"""Default PC glyphs through the production System menu, without a window."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from windows_toolchain import DEFAULT_CXX, windows_env, winpath  # pyright: ignore[reportMissingImports]


class PCFontCatalogGdi(unittest.TestCase):
    def test_default_edit_and_refusal(self):
        compiler = Path(os.environ.get('AT1_WINDOWS_CXX', str(DEFAULT_CXX)))
        if not compiler.is_file() or (os.name != 'nt' and not shutil.which('wslpath')):
            self.skipTest('pinned Windows C++ required')
        if not os.environ.get('AGENT_OUT_DIR'):
            self.fail('run through agent-storage')
        root = Path(os.environ['AGENT_OUT_DIR']) / 'pc font'
        shutil.copytree(ROOT / 'assets/fonts', root / 'assets/fonts')
        exe = root / 'probe.exe'
        include = ROOT / 'upstream/runtime/runtime/include'
        env = windows_env(root)
        # Link the exact production raster consumer, without the unrelated
        # guest VM symbols in the rest of the System translation unit.
        source = (ROOT / 'native/at1_system_menu.cpp').read_text(encoding='utf-8')
        begin = source.index('namespace {\nusing PcAtlas =')
        glyph = source.index('\nbool rasterize_pc_glyph(', begin)
        end = source.index('\n}', glyph) + 2
        probe = root / 'probe.cpp'
        probe.write_text('#include "at1_caption_outline.hpp"\n#include "at1_font_raster.hpp"\n#include "at1_font_profiles.hpp"\n'
                         '#include "at1_native_ui.hpp"\n#define WIN32_LEAN_AND_MEAN\n#define NOMINMAX\n'
                         '#include <windows.h>\nnamespace ps2::at1_system_menu {\n'
                         + source[begin:end] + '}\n'
                         + (ROOT / 'tests/native_pc_font_catalog_gdi.cpp').read_text(encoding='utf-8'),
                         encoding='utf-8')
        sources = [probe, ROOT / 'native/at1_font_raster.cpp']
        subprocess.run([compiler, '-std=c++20', '-O1', '-static', '-ffunction-sections', '-fdata-sections',
                        '-I' + winpath(ROOT / 'native'), '-I' + winpath(include), '-I' + winpath(include.parents[1] / 'core/runtime/include'),
                        *(winpath(source) for source in sources), '-Wl,--gc-sections', '-lgdi32', '-o', winpath(exe)],
                       env=env, check=True, timeout=120)
        if os.name != 'nt':
            # The Windows linker creates the owned PE via the WSL share.
            # Linux launch mediation still requires the execute bit.
            exe.chmod(0o700)

        def run(mode):
            result = subprocess.run([exe, mode], env=env, cwd=root, text=True, capture_output=True, timeout=25)
            self.assertEqual(result.returncode, 0, f'{mode}: {result.stdout}\n{result.stderr}')

        run('default')
        run('serif')
        path = root / 'assets/fonts/profiles.json'
        doc = json.loads(path.read_bytes())
        row = next(p for p in doc['profiles'] if p['id'] == doc['default_profile'])
        row.update(em_height_px=18, baseline_from_tile_top_px=18)
        path.write_text(json.dumps(doc), encoding='utf-8')
        run('edited')
        path.write_bytes(b'{')
        run('refuse')
        path.unlink()
        run('refuse')
        run('caption')


if __name__ == '__main__':
    unittest.main(verbosity=2)
