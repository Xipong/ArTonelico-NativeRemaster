"""Complete production GPU owner control flow, inert WebGPU boundary; no GPU/game."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import os
import shlex
import subprocess
import unittest
from test_gpu_upload_batch import PROJECT, RUNTIME, WGPU


class GPUPageCacheCPU(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.out = Path(os.environ['AGENT_OUT_DIR'])
        cls.binary = cls.out / 'gpu-page-cache-cpu'
        flags = ['-std=c++20', '-O1', '-g', '-ffp-contract=off', '-DPS2_GPU',
                 '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                 '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
                 '-Wno-missing-field-initializers', '-pthread']
        if os.environ.get('AT1_GPU_PAGE_SANITIZE') == '1':
            flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
        cls.command = [*shlex.split(os.environ.get('CXX', 'clang++')), *flags,
                      '-I' + str(RUNTIME / 'runtime/src'), '-I' + str(RUNTIME / 'runtime/include'),
                      '-I' + str(RUNTIME / 'engine/include'), '-I' + str(PROJECT / 'native'),
                      '-I' + str(WGPU / 'include'), str(PROJECT / 'tests/rendering/source_memory/gpu_page_cache_cpu.cpp'),
                      str(RUNTIME / 'runtime/src/gs/gpu/at1_hd_textures.cpp'),
                      str(RUNTIME / 'runtime/src/gs/queue.cpp'), '-o', str(cls.binary)]
        p = subprocess.run(cls.command, capture_output=True, text=True, timeout=180)
        if p.returncode:
            raise RuntimeError(p.stdout + p.stderr)

    def run_case(self, case, mode=0, flag=None, profile=False, binary=None, failure=None):
        env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
        env['PS2_GPU_SUBMIT_THREAD'] = str(mode)
        if flag is not None:
            env['PS2_READBACK_PAGE_CACHE'] = flag
        if profile:
            env['PS2_READBACK_PROFILE'] = '0:0'
        p = subprocess.run([str(binary or self.binary), case], env=env, capture_output=True,
                           text=True, timeout=45)
        self.assertEqual(p.returncode, 1 if failure else 0, p.stdout + p.stderr)
        self.assertIn(failure or 'GPU page cache CPU: PASS', p.stderr if failure else p.stdout)
        print(p.stdout.strip())
        return p

    def test_cold_repeated_full_bytes_scale1_and4(self):
        for mode in (0, 1, 2):
            for case in ('cold1', 'cold4'):
                with self.subTest(mode=mode, case=case):
                    self.run_case(case, mode)

    def test_original_gs_source_packing_and_count_bounds(self):
        for mode in (0, 1, 2):
            for case in ('sequence1', 'sequence4'):
                with self.subTest(mode=mode, case=case):
                    self.run_case(case, mode)
        self.run_case('sequence1', flag='0')

    def test_original_gs_reset_soft_reset_and_state_load_cancel_tickets(self):
        from rendering.presentation.test_gpu_present_ack import scope
        source = (RUNTIME / 'runtime/src/gs/gs.cpp').read_text()
        startup = scope(source, 'static void init_for_window(')
        # Only startup is inert: original reset/load/transfer control flow and
        # complete original GPU owner remain in this executable. No GPU API links.
        overlay = self.out / 'gs-hooks'
        target = overlay / 'gs/gs.cpp'
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(source.replace(startup,
            'static void init_for_window([[maybe_unused]] const WindowTarget *) { build_tables(); }', 1))
        binary = overlay / 'gs-hooks'
        command = self.command[:-1] + [str(binary)]
        command[1:1] = ['-DAT1_PAGE_GS_HOOKS', '-I' + str(overlay),
                        '-I' + str(RUNTIME / 'runtime/src/gs')]
        p = subprocess.run(command, capture_output=True, text=True, timeout=180)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        for mode in (0, 1, 2):
            with self.subTest(mode=mode):
                self.run_case('gs-lifecycle', mode, binary=binary)

    def test_native_capture_preserves_original_tiles_and_replaces_physical_maps(self):
        self.run_case('sequence1')
        for mode in (0, 1, 2):
            with self.subTest(mode=mode):
                self.run_case('capture-bank', mode, flag='0')
        self.run_case('capture-headless', flag='0')

    def test_physical_metrics_reconcile_with_logical_requests(self):
        for enabled in (True, False):
            p = self.run_case('sequence4', profile=True, flag=None if enabled else '0')
            row = next(l for l in p.stderr.splitlines() if 'owner=render values=' in l)
            physical = 280 if enabled else 1120
            self.assertIn(f'physical_maps={physical}/{physical}/1/1', row)
            self.assertIn(f'physical_map_bytes={physical}/{physical * 8192}/8192/8192', row)
            self.assertIn('gpu_bytes=1120/9175040/8192/8192', row)
            if enabled:
                self.assertIn('page_cache_hit_async=840/840/1/1', row)
            else:
                self.assertNotIn('page_cache_hit_', row)

    def test_safety_controls_detect_empty_work_and_late_promotion_bugs(self):
        source = (RUNTIME / 'runtime/src/gs/gpu/gpu.cpp').read_text()
        controls = [
            ('pending-guard', ' || !page_cache_empty_work()', '', 'writers',
             'intervening pending/submitted work reused stale bytes'),
            ('late-stamp', 'page_cache_promote(g_pending.copy_key, mapped, g_pending.profile)',
             'page_cache_promote(page_key(g_pending.offset), mapped, g_pending.profile)',
             'late', 'late map was promoted under a new revision'),
        ]
        for name, old, new, case, failure in controls:
            with self.subTest(control=name):
                self.assertEqual(source.count(old), 1)
                overlay = self.out / name
                target = overlay / 'gs/gpu/gpu.cpp'
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text(source.replace(old, new, 1))
                binary = self.out / name / 'control'
                command = self.command[:-1] + [str(binary)]
                command.insert(1, '-I' + str(overlay))
                command.insert(2, '-I' + str(RUNTIME / 'runtime/src/gs/gpu'))
                p = subprocess.run(command, capture_output=True, text=True, timeout=180)
                self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
                self.run_case(case, binary=binary, failure=failure)
                print(f'CONTROL {name}: rejected as expected: {failure}')

    def test_explicit_baseline_and_invalid_flags(self):
        self.run_case('baseline', flag='0')
        for bad in ('', 'private-invalid-secret', '01', '-1', ' 1'):
            with self.subTest(flag=bad):
                p = self.run_case('baseline', flag=bad)
                self.assertEqual(p.stderr.count('invalid PS2_READBACK_PAGE_CACHE'), 1)
                self.assertNotIn('private-invalid-secret', p.stderr)
        self.run_case('cold1', flag='1')

    def test_async_late_errors_writers_lifecycle_and_refusals(self):
        for mode in (0, 1, 2):
            for case in ('async', 'late', 'errors', 'writers', 'lifecycle', 'refusals', 'rollover'):
                with self.subTest(mode=mode, case=case):
                    self.run_case(case, mode)


if __name__ == '__main__':
    unittest.main()
