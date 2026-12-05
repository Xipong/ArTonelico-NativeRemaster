import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import threading
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/retail_workload'))
from overlay import install
from run import guest_witness, queue_cost, retired_queue_cost
from drawable_proof import consume


@unittest.skipUnless(shutil.which('c++') and sys.platform == 'linux', 'requires a native C++20 compiler')
class RetailClockTest(unittest.TestCase):
    def test_gpu_interval_includes_intervening_and_final_resource_submissions(self):
        times = [(None, i, i * 10) for i in range(1, 6)]
        visuals = [{'source': 100, 'submit': 2}, {'source': 105, 'submit': 4}]
        self.assertEqual(queue_cost(times, visuals, 104), {'gpu_ns': 150, 'gpu_from_source_ns': 120})
        with self.assertRaisesRegex(ValueError, 'Missing Vulkan submission'):
            queue_cost(times[:2] + times[3:], visuals)
        with self.assertRaisesRegex(ValueError, 'No displayed source'):
            queue_cost(times, visuals, 106)

    def test_queue_timing_includes_the_last_shutdown_submission(self):
        log = ('[at1-gpu-queue] begin samples=2 period_ns=1\n'
               '[at1-gpu-queue] submit=1 elapsed_ns=8\n'
               '[at1-gpu-queue] submit=2 elapsed_ns=12\n'
               '[at1-gpu-queue] end samples=2\n'
               '[workload-queue-retired] visual=1 final=2 acquired=1 presented=1\n')
        expected = {'gpu_ns':20, 'gpu_from_source_ns':20, 'gpu_submissions':2, 'gpu_shutdown_submissions':1,
                    'wsi_acquired':1, 'wsi_presented':1}
        self.assertEqual(retired_queue_cost(log, [{'source':100, 'submit':1}], 100), expected)
        for old, new in [('submit=1', 'submit=0'), ('final=2', 'final=3'), ('acquired=1', 'acquired=2')]:
            with self.subTest(new=new), self.assertRaises(ValueError):
                retired_queue_cost(log.replace(old, new), [{'source':100, 'submit':1}])

    def test_current_and_historical_renderers_report_after_surface_release(self):
        from overlay import GPU, transform
        current = (ROOT / GPU).read_text()
        finish = '    at1VkFinishQueueTiming(g_device);'
        final = '    release(g_surface,at1VkSurfaceRelease);\n'
        self.assertIn(final + finish, current)
        early = 'void finish_visual_output() {\n'
        historical = current.replace(final + finish + '\n', final).replace(early, early + finish + '\n')
        observed = transform('gpu', current, False)
        self.assertEqual(transform('gpu', historical, False), observed)
        self.assertLess(observed.index(final), observed.index(finish))
        self.assertLess(observed.index(finish), observed.index('[workload-queue-retired]'))
        self.assertLess(observed.index('[workload-queue-retired]'), observed.index('    release(g_device,at1VkDeviceRelease);'))

    def test_every_present_is_hashed_even_when_only_one_picture_is_retained(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            done = threading.Event()
            done.set()
            def fixture(ordinal, rgb):
                target = folder/'pictures'/str(ordinal)
                target.mkdir(parents=True)
                (target/'present_00007.ppm').write_bytes(
                    b'P6\n# native-vulkan-drawable source_frame=7 source=1x1 viewport=0,0,1,1 blit_flags=0x0\n1 1\n255\n'+rgb)
            fixture(1, b'abc')
            fixture(2, b'xyz')
            result = consume(folder, [7,7], {2}, 1, 1, done)
            self.assertEqual(result['checked_drawables'], 2)
            self.assertEqual(list(result['pixels']), [2])
            self.assertFalse((folder/'pictures/1').exists())
            self.assertTrue((folder/'pictures/2/present_00007.ppm').is_file())
            self.assertEqual(len((folder/'display-hashes.jsonl').read_text().splitlines()), 2)
            self.assertEqual(hashlib.sha256((folder/'display-hashes.jsonl').read_bytes()).hexdigest(),
                             result['all_output_sha256'])

    def test_state_source_and_completion_are_independently_witnessed(self):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            pad = 'p1 101 2000 128 128 128 128 255 255 1'
            rows = ['ps2-inputs 1', 'check-every 15 slices 64', pad, 'h 105 1234abcd', 'e 110']
            path = folder / 'guest.inputs'
            path.write_text('\n'.join(rows) + '\n')
            state = guest_witness(folder, 110, 10)
            self.assertEqual(state['ee_checkpoints'], 1)
            path.write_text('\n'.join(rows).replace('2000','1000') + '\n')
            self.assertNotEqual(guest_witness(folder, 110, 10)['pad_sha256'], state['pad_sha256'])
            path.write_text('\n'.join(row for row in rows if not row.startswith('h ')) + '\n')
            with self.assertRaisesRegex(ValueError, 'guest checkpoints'):
                guest_witness(folder, 110, 10)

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
    const unsigned char producer[4] = {5,6,7,8};
    audio.event('P', 1, 4.0, nullptr, [](double) {}, producer);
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
                self.assertIn('spu_pcm_sha256='+hashlib.sha256(bytes([5,6,7,8])).hexdigest(),log)
                self.assertIn('audio_events=4 delivered_bytes=4 checked=1', log)
            replay = subprocess.run([exe], env=env | {'AT1_TEST_AUDIO_REPLAY':tape},
                                    capture_output=True, text=True, check=True)
            self.assertIn('delivered_bytes=4 checked=0', replay.stderr)
            self.assertNotIn('pcm_sha256=', replay.stderr)


if __name__ == '__main__':
    unittest.main()
