"""SDL owner → production mapping → explicit edge handoff → original skip."""
from pathlib import Path
import os, shlex, shutil, subprocess, tempfile, unittest
from test_movie_skip_source import gate, UNIT
ROOT=Path(__file__).resolve().parents[2]
class MovieSkipHost(unittest.TestCase):
    def test_sdl_to_original_skip(self):
        if not UNIT.is_file():self.skipTest('private original AOT unavailable')
        compiler=os.environ.get('CXX') or shutil.which('c++')
        if not compiler:self.skipTest('C++20 compiler unavailable')
        if os.environ.get('SDL2_INCLUDE_DIR'):
            flags=['-I'+os.environ['SDL2_INCLUDE_DIR']];libs=[os.environ.get('SDL2_LIBRARY','-lSDL2')]
        elif shutil.which('sdl2-config'):
            flags=shlex.split(subprocess.check_output(['sdl2-config','--cflags'],text=True))
            libs=shlex.split(subprocess.check_output(['sdl2-config','--libs'],text=True))
        else:self.skipTest('SDL2 headers unavailable')
        scaffold=(ROOT/'tests/runtime/movie_skip_source.cpp').read_text();self.assertEqual(scaffold.count('int main(){'),1)
        prefix=scaffold.split('int main(){',1)[0];self.assertEqual(prefix.count('/* ORIGINAL_GATE */'),1)
        code=prefix.replace('/* ORIGINAL_GATE */',gate(UNIT.read_text()))+(ROOT/'tests/runtime/movie_skip_host.cpp').read_text()
        with tempfile.TemporaryDirectory() as directory:
            source=Path(directory)/'host.cpp';binary=Path(directory)/'host';source.write_text(code)
            command=[compiler,'-std=c++20','-O1','-fsanitize=undefined','-fno-sanitize-recover=all',*flags]
            command+=['-I'+str(ROOT/p) for p in ('upstream/runtime/host','native','upstream/runtime/runtime/include')]
            command+=[str(source),str(ROOT/'upstream/runtime/host/keymap.cpp'),*libs,'-o',str(binary)]
            p=subprocess.run(command,capture_output=True,text=True,timeout=90);self.assertEqual(p.returncode,0,p.stdout+p.stderr)
            p=subprocess.run([str(binary)],capture_output=True,text=True,timeout=30);self.assertEqual(p.returncode,0,p.stdout+p.stderr)
            self.assertIn('SDL movie skip PASS:',p.stdout)
    def test_window_keeps_start_without_menu_lease(self):
        text=(ROOT/'upstream/runtime/host/window.cpp').read_text()
        self.assertIn('pressed |= native_menu ? at1_host_input::menu_keyboard_buttons(g_keys,state) : desktop_input::buttons(g_keys, state);',text)
        self.assertIn('g_desktop.handle(e, !g_menu.is_open() && !g_port_gate[0].blocked()',text)
        # Digital edges now cross ActionQueue, not the sampled pad setter.
        start=text.index('void drain_native_actions() {')
        end=text.index('// Keys, buttons and the mouse for the menu.',start)
        self.assertIn('ps2::submit_native_input(event);',text[start:end])
if __name__=='__main__':unittest.main()
