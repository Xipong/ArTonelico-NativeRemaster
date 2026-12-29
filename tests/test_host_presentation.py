"""Exercise the host scheduling boundary and the native SDL audio callback."""
from pathlib import Path
import os
import re
import shlex
import shutil
import subprocess
import tempfile
import unittest
from native_fixture_build import core_includes, runtime_core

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
                                  *('-I' + str(path) for path in core_includes()),
                                  str(ROOT / 'tests/host_presentation_cpu.cpp'),
                                  '-o', str(cls.binary)], check=True, timeout=120)

    def test_source_can_progress_while_swapchain_calls_are_blocked(self):
        binary = self.out / 'surface-worker'
        compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        runtime = ROOT / 'upstream/runtime'
        subprocess.run(compiler + ['-std=c++20', '-Wall', '-Wextra', '-Werror', '-pthread',
                                  '-I' + str(runtime / 'runtime/src/render/gpu'),
                                  '-I' + str(runtime / 'runtime/include'),
                                  *('-I' + str(path) for path in core_includes()),
                                  str(runtime_core() / 'tests/surface_worker_cpu.cpp'),
                                  '-o', str(binary)], check=True, timeout=120)
        subprocess.run([binary], check=True, timeout=10)

    def test_blocked_sdl_window_allows_source_and_pcm_progress(self):
        from sdl_host_build import build
        binary = self.out / 'blocked-window'
        host = ROOT / 'upstream/runtime/host'
        build(binary, ROOT / 'tests/rendering/presentation/blocked_window_sdl.cpp', host.parent / 'core/host/stretch.cpp')
        subprocess.run([binary], check=True, timeout=15,
                       env={**os.environ, 'SDL_AUDIODRIVER':'dummy'})

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def test_real_boundary_and_persistent_settings(self):
        result = subprocess.run([str(self.binary), str(self.out)], text=True, capture_output=True, timeout=30,
                                env={**os.environ,'AT1_SOURCE_ACK_WINDOW':'200:201,202:202'})
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('PASS', result.stdout)
        ack = re.findall(r'^\[native-source-ack\] frame=(\d+) nanoseconds=(\d+)$',result.stderr,re.M)
        self.assertEqual([int(frame) for frame,_ in ack],[200,202])
        self.assertLessEqual(int(ack[0][1]),int(ack[1][1]))

    def test_full_route_buffers_unique_presents_until_exit_and_marks_overflow(self):
        result = subprocess.run([str(self.binary), 'route'], text=True, capture_output=True,
                                timeout=30, env={**os.environ,'AT1_SOURCE_ACK_ROUTE':'1',
                                                 'AT1_SOURCE_ACK_WINDOW':'200:201'})
        self.assertEqual(result.returncode, 0, result.stderr[-1000:])
        lines = result.stderr.splitlines()
        self.assertEqual(lines[0],'[native-source-ack-route] begin')
        footer = re.fullmatch(r'\[native-source-ack-route\] end records=(\d+)', lines[-1])
        self.assertIsNotNone(footer)
        count = int(footer[1])
        self.assertGreater(count, 0)
        self.assertLessEqual(count, 36001)
        records = lines[1:-1]
        if count < 36001:
            self.assertEqual(records.pop(), '[native-source-ack-overflow]')
        acks = [re.fullmatch(r'\[native-source-ack\] frame=(\d+) nanoseconds=(\d+)', row)
                for row in records]
        self.assertTrue(all(acks))
        self.assertEqual([int(row[1]) for row in acks], list(range(8, 8 + count)))
        stamps = [int(row[2]) for row in acks]
        self.assertEqual(stamps,sorted(stamps))

    def test_render_tail_preserves_timestamps_and_defers_io_across_owners(self):
        unit, binary = self.out/'route-tail.cpp', self.out/'route-tail'
        unit.write_text(r'''
#include "ps2/at1_tail_trace.hpp"
#include <chrono>
#include <thread>

int main() {
    namespace trace = ps2::tail_trace;
    trace::DeferEvents deferred;
    const trace::Clock::time_point begin{std::chrono::microseconds(31)};
    const trace::Clock::time_point end{std::chrono::microseconds(39)};
    trace::event("seal", 11, 2, 3, begin, end);
    const auto append = [&] {
        for (unsigned i = 0; i < trace::event_limit/2 + 1; ++i)
            trace::event("worker", 12, i, 0, begin, end);
    };
    std::thread worker(append);
    append();
    worker.join();
    std::fputs("[work finished]\n", stderr);
}
''')
        compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or '')
        subprocess.run(compiler + ['-std=c++20', '-Wall', '-Wextra', '-Werror', '-pthread',
                                   '-I' + str(ROOT/'upstream/runtime/runtime/include'),
                                   *('-I' + str(path) for path in core_includes()),
                                   str(unit), '-o', str(binary)], check=True, timeout=30)
        result = subprocess.run([str(binary)], capture_output=True, text=True, check=True,
                                timeout=10, env={**os.environ, 'AT1_RENDER_TAIL_TRACE': '11:12'})
        lines = result.stderr.splitlines()
        self.assertEqual(lines[0], '[work finished]')
        self.assertEqual(lines[1], '[at1-tail] kind=seal frame=11 a=2 b=3 begin=31000 end=39000')
        workers = lines[2:-1]
        self.assertTrue(workers)
        for row in workers:
            self.assertRegex(row, r'^\[at1-tail\] kind=worker frame=12 a=\d+ b=0 begin=31000 end=39000$')
        self.assertEqual(lines[-1], '[at1-tail] event limit reached')


if __name__ == '__main__':
    unittest.main()
