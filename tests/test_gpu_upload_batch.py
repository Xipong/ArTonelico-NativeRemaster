"""Actual gpu.cpp upload/cache/submit/readback code, fake WebGPU C API only.

No GPU library, game, shader compiler or window is linked/launched. The fixture
includes the production software GS address/pixel helpers for the VRAM oracle;
only unrelated hardware-route/tile-worker hooks are disabled. Run via
scripts/agent-storage; AT1_RUNTIME_ROOT/AT1_WGPU_ROOT override shared discovery.
"""
from __future__ import annotations

import os
from pathlib import Path
import shlex
import subprocess
import unittest

PROJECT = Path(__file__).resolve().parents[1]
WORK = Path('/home/xipong/agent-work-main')
RUNTIME = Path(os.environ.get('AT1_RUNTIME_ROOT', WORK / 'builds/ArTonelicoNative/private/runtime-desktop-v2'))
WGPU = Path(os.environ.get('AT1_WGPU_ROOT', WORK / 'toolchains/ps2-native-deps/windows-x64/wgpu-native'))


class GPUUploadBatchCPU(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        out = os.environ.get('AGENT_OUT_DIR')
        if not out:
            raise RuntimeError('Run through scripts/agent-storage: AGENT_OUT_DIR required')
        cls.binary = Path(out) / 'gpu-upload-batch-cpu'
        flags = ['-std=c++20', '-O1', '-g', '-ffp-contract=off', '-DPS2_GPU',
                 '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                 '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
                 '-Wno-missing-field-initializers', '-pthread']
        if os.environ.get('AT1_GPU_UPLOAD_SANITIZE') == '1':
            flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
        cmd = [*shlex.split(os.environ.get('CXX', 'clang++')), *flags,
               '-I' + str(RUNTIME / 'runtime/src'), '-I' + str(RUNTIME / 'runtime/include'),
               '-I' + str(WGPU / 'include'), str(PROJECT / 'tests/gpu_upload_batch_cpu.cpp'),
               str(RUNTIME / 'runtime/src/gs/gpu/at1_hd_textures.cpp'),
               '-o', str(cls.binary)]
        proc = subprocess.run(cmd, capture_output=True, text=True, timeout=180)
        if proc.returncode:
            raise RuntimeError('CPU harness compilation failed:\n' + proc.stdout + proc.stderr)

    def run_case(self, case, mode=0):
        env = os.environ.copy()
        for key in list(env):
            if key.startswith('PS2_'):
                del env[key]
        env['PS2_GPU_SUBMIT_THREAD'] = str(mode)
        proc = subprocess.run([str(self.binary), case], env=env,
                              capture_output=True, text=True, timeout=40)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn('GPU upload batching CPU: PASS', proc.stdout)
        print(proc.stdout.strip())

    def test_1120_small_uploads_keep_one_submit_dispatch_and_cache_write(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('bulk', mode)

    def test_ring_wrap_variable_sizes_pins_and_byte_exact_cache_hits(self):
        self.run_case('ring')

    def test_physical_aliases_are_not_one_unordered_dispatch(self):
        self.run_case('hazards')

    def test_per_frame_aspect_sentinel_4_3_and_16_9(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('aspect', mode)

    def test_clut_current_slot_reuse_raw_bytes_order_and_invalidation(self):
        self.run_case('clut-reuse')

    def test_alias_clut_partial_image_copy_and_readback_order(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('ordering', mode)

    def test_resolve_copy_one_submit_deferred_map_and_async_lifecycle(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('readback', mode)

    def test_profile_submit_preserves_resolve_copy_tail(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('readback-profile', mode)


if __name__ == '__main__':
    unittest.main()
