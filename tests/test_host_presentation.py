"""Portable tests of the actual host boundary; no game, SDL, GPU or Wine."""
from pathlib import Path
import os
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class HostPresentation(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='host-presentation-', dir=os.environ.get('AGENT_RUN_DIR'))
        cls.out = Path(cls.temp.name)
        compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        if not compiler:
            raise RuntimeError('a C++20 compiler is required')
        cls.binary = cls.out / 'presentation-cpu'
        subprocess.run(compiler + ['-std=c++20', '-Wall', '-Wextra', '-Werror', '-pthread',
                                  '-I' + str(ROOT / 'native'),
                                  '-I' + str(ROOT / 'upstream/runtime/host'),
                                  str(ROOT / 'tests/host_presentation_cpu.cpp'),
                                  '-o', str(cls.binary)], check=True, timeout=120)

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def test_real_boundary_and_persistent_settings(self):
        result = subprocess.run([str(self.binary), str(self.out)], text=True, capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('PASS', result.stdout)

    def test_threaded_owner_wiring_and_capture_exclusion(self):
        # Structural integration guard; the Win32 runner separately EXECUTES
        # these exact owner functions with a real private-desktop SDL renderer.
        source = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
        self.assertIn('g_scheduled_sdl = threads && !g_gpu_present;', source)
        self.assertIn('g_scheduled_gpu = threads && g_gpu_present && !external;', source)
        self.assertIn('ps2::gs::gpu::set_scheduled_presentation(g_scheduled_gpu);', source)
        self.assertIn('if (g_scheduled_gpu) return;', source)
        self.assertIn('!g_scheduled_sdl && !g_scheduled_gpu', source)
        self.assertIn('ps2::gs::gpu::suspend_presentation();', source)
        self.assertIn('ps2::gs::gpu::set_scheduled_presentation(false);', source)
        self.assertIn('&& ps2::g_options.frames_dir.empty()', source)
        loop = source.split('    while (!done.load()) {', 1)[1].split('    emulation.join();', 1)[0]
        self.assertEqual(loop.count('service_sdl_presentation();'), 1)
        self.assertIn('host_presentation::boundary.work_budget_ms(8.0)', loop)
        self.assertIn('const int timeout = presentation_wait_timeout();', loop)
        self.assertNotIn('continue;', loop)  # instrumentation must not bypass pump
        callback = source.split('void on_vblank() {', 1)[1].split('void hold_for_menu()', 1)[0]
        self.assertNotIn('service_sdl_presentation();', callback)
        self.assertIn('present();\n    pace();', callback)

    def test_gpu_reset_and_async_completion_seams(self):
        source = (ROOT / 'upstream/runtime/runtime/src/gs/gpu/gpu.cpp').read_text()
        reset = source.split('void reset_downloads(bool cancel_pending) {', 1)[1].split('\n}', 1)[0]
        self.assertIn('reset_presentation();', reset)  # hard/soft reset and load's existing seam
        self.assertIn('reset_downloads(true); // before direct queue writes', source)
        self.assertIn('j.present_frame = present_view ? present_frame : 0;', source)
        self.assertIn('acknowledge_present(j.present_frame, presented);', source)
        self.assertIn('fail_lost_presentation();', source)
        self.assertIn('static_cast<int>(post::g_blit[5])', source)  # viewport and shader agree
        self.assertIn('g_picture.widescreen', source)

    def test_ui_consumers_share_one_preset_owner(self):
        owner = ROOT / 'native/at1_player_settings.hpp'
        self.assertEqual(owner.read_bytes(), (ROOT / 'upstream/runtime/host/at1_player_settings.hpp').read_bytes())
        frontend = (ROOT / 'native/at1_launcher_frontend.cpp').read_text()
        host = (ROOT / 'upstream/runtime/host/window.cpp').read_text()
        self.assertIn('at1_player_settings::presentation_rates', frontend)
        self.assertIn('combo(settings, presentation_labels, fps_id', frontend)
        self.assertIn('host_settings::cycle(g_settings.draft.fps,step,at1_player_settings::presentation_rates)', host)


if __name__ == '__main__':
    unittest.main()
