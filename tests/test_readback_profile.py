"""Private bounded readback diagnostics: deterministic CPU only, no GPU/game.
Run through scripts/agent-storage with the shared scripts/agent-python.
"""
from __future__ import annotations
import os
import re
from pathlib import Path
import shlex
import subprocess
import unittest

PROJECT = Path(__file__).resolve().parents[1]
RUNTIME = Path(os.environ.get('AT1_RUNTIME_ROOT', PROJECT / 'upstream/runtime'))
SOURCE = r'''
#include "gs/readback_profile.hpp"
#include <cassert>
#include <string>
static unsigned clocks = 0;
// Link-local deterministic replacement: exercise real Scope gating, no test hook
// or callback change in the production profiler.
namespace std::chrono {
steady_clock::time_point steady_clock::now() noexcept {
    return time_point(nanoseconds(++clocks * 100ull));
}
}
namespace rb = ps2::gs::readback_profile;
int main(int argc, char **argv) {
    assert(argc == 2);
    const std::string mode = argv[1];
    for (const char *bad : {"", "1", "1:", ":2", "1:2:3", "-1:2", "+1:2", " 1:2", "1:2 ",
                            "0x1:2", "2:1", "0:64", "4294967296:4294967296", "999999999999999999999:1"})
        assert(!rb::parse(bad).on);
    assert(rb::parse("0:0").on && rb::parse("0:63").on);
    assert(rb::parse("4294967295:4294967295").on);
    if (mode == "disabled") {
        assert(!rb::config.on);
        { rb::Scope s(rb::token(5401, rb::EE), rb::ee_post_wake_ns); }
        rb::add(rb::render_token(), rb::gpu_bytes, 8192);
        rb::ee_boundary(5407); rb::render_boundary(5407); rb::session_stop();
        assert(clocks == 0);
    } else if (mode == "bounds") {
        assert(rb::config.on && !rb::token(5398, rb::EE) && !rb::token(5407, rb::EE));
        assert(rb::token(5399, rb::EE) && rb::token(5406, rb::EE));
        { rb::Scope s(rb::token(5398, rb::EE), rb::ee_post_wake_ns); }
        assert(clocks == 0);
    } else {
        assert(rb::config.on);
        rb::render_boundary(5401);
        const auto render = rb::render_token();
        const auto post = rb::post_token(render);
        for (unsigned k = 0; k < 1120; ++k) {
            const auto ee = rb::token(5401, rb::EE);
            rb::add(ee, rb::ee_read); rb::add(ee, rb::qwords, 48);
            rb::add(render, rb::gpu_bytes, 8192); rb::add(render, rb::packed_bytes, 768);
            rb::Scope s(ee, rb::ee_post_wake_ns);
        }
        assert(clocks == 2240);
        rb::render_boundary(5402); // origin token remains 5401, not latest frame
        rb::add(post, rb::post_job_ns, 17);
        rb::add(render, rb::range_first, 16384); rb::add(render, rb::range_first, 0);
        if (mode == "flush") {
            rb::ee_boundary(5406); // inclusive: no early flush
            assert(!rb::flushed[rb::EE]);
            rb::ee_boundary(5407); // no more readbacks needed to flush
            rb::render_boundary(5407);
            rb::session_stop(); rb::ee_boundary(5408); rb::render_boundary(5408);
        } else { rb::session_stop(); rb::session_stop(); }
    }
    std::puts("readback profile CPU: PASS");
}
'''

class ReadbackProfileCPU(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        out = Path(os.environ['AGENT_OUT_DIR'])
        source = out / 'readback-profile.cpp'
        source.write_text(SOURCE)
        cls.binary = out / 'readback-profile-cpu'
        cls.out = out
        subprocess.run([*shlex.split(os.environ.get('CXX', 'clang++')), '-std=c++20', '-O1',
                        '-Wall', '-Wextra', '-Werror', '-pthread',
                        '-I' + str(RUNTIME / 'runtime/src'), str(source), '-o', str(cls.binary)],
                       check=True, capture_output=True, text=True, timeout=60)

    def run_case(self, mode, interval=None):
        env = os.environ.copy()
        env.pop('PS2_READBACK_PROFILE', None)
        if interval is not None:
            env['PS2_READBACK_PROFILE'] = interval
        p = subprocess.run([str(self.binary), mode], env=env, capture_output=True, text=True, timeout=10)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('readback profile CPU: PASS', p.stdout)
        return p.stderr

    def test_enabled_actual_gpu_fake_api_modes_and_fallbacks(self):
        # Include the existing complete production-source fake API harness, then
        # exercise the real terminal boundary. No production test hooks needed.
        project = Path(__file__).resolve().parents[1]
        source = self.out / 'readback-profile-gpu.cpp'
        source.write_text('#define main fixture_main\n#include "' +
                          str(project / 'tests/gpu_upload_batch_cpu.cpp') +
                          '"\n#undef main\nint main(int argc, char **argv) {\n'
                          'int result = fixture_main(argc, argv);\n'
                          'ps2::gs::readback_profile::ee_boundary(1);\n'
                          'ps2::gs::readback_profile::render_boundary(1);\n'
                          'return result; }\n')
        binary = self.out / 'readback-profile-gpu'
        wgpu = Path(os.environ.get('AT1_WGPU_ROOT', PROJECT / 'third_party/webgpu-headers'))
        flags = ['-std=c++20', '-O1', '-g', '-ffp-contract=off', '-DPS2_GPU',
                 '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                 '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
                 '-Wno-missing-field-initializers', '-pthread']
        subprocess.run([*shlex.split(os.environ.get('CXX', 'clang++')), *flags,
                        '-I' + str(RUNTIME / 'runtime/src'), '-I' + str(RUNTIME / 'runtime/include'),
                        '-I' + str(wgpu / 'include'), '-I' + str(PROJECT / 'native'),
                        '-I' + str(RUNTIME / 'engine/include'), str(source),
                        str(RUNTIME / 'runtime/src/gs/gpu/at1_hd_textures.cpp'), '-o', str(binary)],
                       check=True, capture_output=True, text=True, timeout=180)
        for mode in (0, 1, 2):
            with self.subTest(mode=mode):
                env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
                env['PS2_READBACK_PROFILE'] = '0:0'
                env['PS2_GPU_SUBMIT_THREAD'] = str(mode)
                p = subprocess.run([str(binary), 'readback'], env=env, capture_output=True,
                                   text=True, timeout=40)
                self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
                rows = p.stderr.splitlines()
                render = next(l for l in rows if 'frame=0 owner=render ' in l)
                post = next(l for l in rows if 'frame=0 owner=post ' in l)
                for metric in ('gpu_sync=4/4/1/1', 'gpu_async_attempt=10/10/1/1',
                               'gpu_async_accept=8/8/1/1', 'gpu_async_busy=2/2/1/1',
                               'async_map_failure=2/2/1/1', 'finish_serial_mismatch=2/2/1/1',
                               'finish_missing=2/2/1/1', 'async_finish_success=4/4/1/1'):
                    self.assertIn(metric, render)
                metrics = lambda row: {name: tuple(map(int, values)) for name,*values in
                    re.findall(r'(\w+)=(\d+)/(\d+)/(\d+)/(\d+)', row)}
                rendered, posted = metrics(render), metrics(post)
                # Submission batching may change. The profiler must still
                # report the selected mode and account for every observed job.
                modes = rendered['submit_mode']
                self.assertGreater(modes[0], 0)
                self.assertEqual(modes[1:], (modes[0]*mode, mode, mode))
                submitted = rendered.get('queue_submit', (0,))[0] + posted.get('queue_submit', (0,))[0]
                self.assertEqual(submitted, modes[0])
                for event in ('pump_ns', 'map_observed_ns', 'copy_unmap_ns'):
                    self.assertGreater(rendered[event][0], 0)
                if mode:
                    self.assertGreater(posted['post_job_ns'][0], 0)

    def test_disabled_has_no_clock_or_output(self):
        self.assertEqual(self.run_case('disabled'), '')

    def test_invalid_interval_is_disabled_and_secret_free(self):
        out = self.run_case('disabled', 'private-invalid-value')
        self.assertIn('invalid interval', out)
        self.assertNotIn('private-invalid-value', out)
        self.assertNotIn('frame=', out)

    def test_decimal_inclusive_bounds_and_fixed_capacity(self):
        self.assertEqual(self.run_case('bounds', '5399:5406'), '')

    def check_aggregate(self, out):
        lines = out.splitlines()
        self.assertEqual(len(lines), 27) # 8 frames x 3 owners + 3 terminal rows
        ee = next(l for l in lines if 'frame=5401 owner=ee ' in l)
        render = next(l for l in lines if 'frame=5401 owner=render ' in l)
        post = next(l for l in lines if 'frame=5401 owner=post ' in l)
        self.assertIn('ee_read=1120/1120/1/1', ee)
        self.assertIn('qwords=1120/53760/48/48', ee)
        self.assertIn('ee_post_wake_ns=1120/112000/100/100', ee)
        self.assertIn('gpu_bytes=1120/9175040/8192/8192', render)
        self.assertIn('packed_bytes=1120/860160/768/768', render)
        self.assertIn('range_first=2/16384/0/16384', render)
        self.assertIn('post_job_ns=1/17/17/17', post)
        self.assertNotIn('gpu_bytes=', ee)
        self.assertNotIn('ee_post_wake_ns=', render)

    def test_all_1120_requests_aggregate_and_flush_after_reads_stop(self):
        out = self.run_case('flush', '5399:5406')
        self.check_aggregate(out)
        self.assertEqual(out.count('reason=interval_complete'), 1)
        self.assertEqual(out.count('reason=fifo_interval_complete'), 2)
        self.assertNotIn('session_stop_snapshot', out)

    def test_session_stop_flush_is_explicit_partial_snapshot_and_idempotent(self):
        out = self.run_case('session', '5399:5406')
        self.check_aggregate(out)
        self.assertEqual(out.count('reason=session_stop_snapshot'), 3)

if __name__ == '__main__':
    unittest.main()
