from pathlib import Path
import subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[1]
class NativeMusicSettings(unittest.TestCase):
 def test_unicode_persistence_and_staged_selection(self):
  with tempfile.TemporaryDirectory() as folder:
   folder=Path(folder);exe=folder/'settings'
   subprocess.run(['g++','-std=c++20','-O1','-Wall','-Wextra','-Werror','-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(ROOT/'native'),str(ROOT/'tests/native_music_settings_cpu.cpp'),'-o',str(exe)],check=True,timeout=60)
   subprocess.run([str(exe),str(folder)],check=True,timeout=10)
 def test_native_control_wiring(self):
  source=(ROOT/'native/at1_launcher_frontend.cpp').read_text()
  self.assertIn('apply_audio_selection(next, music_changed, text(settings, music_id)',source)
  self.assertIn('music_changed = false; scroll_y = 0;',source)
  self.assertIn('music_id && notification == EN_CHANGE && !app->populating',source)
  self.assertIn('if (!path.empty()) { app->music_changed = true; set(w, music_id, path); }',source)
  self.assertIn('GetOpenFileNameW(&d)',source)
  self.assertIn('OFN_NOCHANGEDIR | OFN_DONTADDTORECENT',source)
  self.assertIn('else if (id == cancel_id) app->close_settings();',source)
  self.assertNotIn('AT1_LOSSLESS_GAME_LOOPS',source)
  self.assertEqual((ROOT/'native/at1_player_settings.hpp').read_bytes(),(ROOT/'upstream/runtime/host/at1_player_settings.hpp').read_bytes())
if __name__=='__main__':unittest.main()
