import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/retail_workload'))
from overlay import install


@unittest.skipUnless(shutil.which('c++') and sys.platform == 'linux', 'requires a native C++20 compiler')
class RetailClockTest(unittest.TestCase):
    def test_idle_replay_waits_for_the_next_source(self):
        # Compile the actual instrumented admission predicate and the stock
        # window timeout. A permanently overdue cap exposed the old poll loop.
        from overlay import GPU, WINDOW, transform
        def definition(source, signature):
            begin = source.index(signature)
            return source[begin:source.index('\n}', begin) + 2]
        gpu = definition(transform('gpu', (ROOT / GPU).read_text(), False),
                         'bool scheduled_picture_available() {')
        wait = definition((ROOT / WINDOW).read_text(), 'int presentation_wait_timeout() {')
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            header = ROOT / 'tools/retail_workload/clock.hpp'
            # The native SHA header is project-relative to the installed host header.
            target = directory / 'upstream/runtime/host/retail_workload_clock.hpp'
            target.parent.mkdir(parents=True)
            shutil.copyfile(header, target)
            (directory / 'native').mkdir()
            shutil.copyfile(ROOT / 'native/at1_sha256.hpp', directory / 'native/at1_sha256.hpp')
            fixture = directory / 'idle.cpp'
            fixture.write_text(r"""
#include "upstream/runtime/host/retail_workload_clock.hpp"
#include <atomic>
#include <cassert>
struct { bool available = true; } g_picture;
bool g_scheduled_presentation = true, g_surface = true, g_surface_width = true, g_surface_height = true;
std::atomic_bool g_device_lost = false;
namespace ps2::renderer::gpu {
""" + gpu + r"""
}
bool g_window = true, g_scheduled_gpu = true;
enum { SDL_WINDOW_MINIMIZED = 1, SDL_WINDOW_HIDDEN = 2 };
int SDL_GetWindowFlags(bool) { return 0; }
namespace host_presentation { struct { int wait_timeout_ms(int) { return 0; } } boundary; }
""" + wait + r"""
int main() {
    auto &clock = at1::workload_clock::images();
    assert(presentation_wait_timeout() == 0); // a normal retained picture is due
    clock.active = true;
    assert(presentation_wait_timeout() == 4); // no replay image due at this time
    clock.presenting = true;
    assert(presentation_wait_timeout() == 0); // admit the recorded output
    g_picture.available = false;
    assert(presentation_wait_timeout() == 4); // even then, an actual source is required
}
""")
            exe = directory / 'idle'
            subprocess.run(['c++', '-std=c++20', '-pthread', str(fixture), '-o', str(exe)], check=True)
            env = {k:v for k,v in os.environ.items() if k != 'AT1_TEST_VISUAL_REPLAY'}
            subprocess.run([exe], env=env, check=True)

    def test_record_and_replay_observes_real_callback_content(self):
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp)
            # Exercise the installed header location used by both game owners.
            for path in ('native/at1_sha256.hpp', 'upstream/runtime/host/window.cpp',
                         'upstream/runtime/runtime/src/render/gpu/gpu.cpp'):
                dest = tree / path
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(ROOT / path, dest)
            install(tree, False)
            example = tree / 'example.cpp'
            example.write_text(r"""
#include "upstream/runtime/host/retail_workload_clock.hpp"
int main() {
    auto &audio = at1::workload_clock::audio();
    unsigned char output[4] = {};
    audio.event('P', 32, 4.0, nullptr, [](double) {});
    audio.event('F', 0, 4.2, nullptr, [](double) {});
    audio.event('W', 0, 0.01, nullptr, [](double) {});
    audio.event('C', 4, 4.5, output, [&](double t) {
        for(unsigned i=0;i<4;++i) output[i]=static_cast<unsigned char>(i+2*t);
    });
    audio.before_close();
    audio.finish();
}
""")
            exe = tree / 'example'
            subprocess.run(['c++','-std=c++20', '-pthread', str(example), '-o', str(exe)], check=True)
            tape = str(tree / 'audio.tsv')
            env = {k:v for k,v in os.environ.items() if not k.startswith('AT1_TEST_AUDIO_')}
            digest = hashlib.sha256(bytes([9,10,11,12])).hexdigest()
            for extra in ({'AT1_TEST_AUDIO_RECORD':tape},
                          {'AT1_TEST_AUDIO_REPLAY':tape,'AT1_TEST_AUDIO_VALIDATE':'1'}):
                log = subprocess.run([exe], env=env | extra, capture_output=True, text=True, check=True).stderr
                self.assertIn(f'pcm_sha256={digest}', log)
                self.assertIn('audio_events=4 delivered_bytes=4 checked=1', log)
            replay = subprocess.run([exe], env=env | {'AT1_TEST_AUDIO_REPLAY':tape},
                                    capture_output=True, text=True, check=True)
            self.assertIn('delivered_bytes=4 checked=0', replay.stderr)
            self.assertNotIn('pcm_sha256=', replay.stderr)


if __name__ == '__main__':
    unittest.main()
