"""Actual gpu.cpp upload/cache/submit/readback code, fake WebGPU C API only.

No GPU library, game, shader compiler or window is linked/launched. The fixture
includes the production software GS address/pixel helpers for the VRAM oracle;
only unrelated hardware-route/tile-worker hooks are disabled. Run via
scripts/agent-storage; AT1_RUNTIME_ROOT/AT1_WGPU_ROOT override shared discovery.
"""
from __future__ import annotations

import os
from pathlib import Path
import re
import shlex
import struct
import subprocess
import tempfile
import unittest

PROJECT = Path(__file__).resolve().parents[1]
WORK = Path('/home/xipong/agent-work-main')
RUNTIME = Path(os.environ.get('AT1_RUNTIME_ROOT', PROJECT / 'upstream/runtime'))
WGPU = Path(os.environ.get('AT1_WGPU_ROOT', PROJECT / 'tests/vendor/wgpu-native'))


class GPUUploadBatchCPU(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        out = os.environ.get('AGENT_OUT_DIR')
        if not out:
            raise RuntimeError('Run through scripts/agent-storage: AGENT_OUT_DIR required')
        cls.binary = Path(out) / 'gpu-upload-batch-cpu'
        cls.fixture_root = tempfile.TemporaryDirectory(prefix='clut-locale-')
        cls.addClassCleanup(cls.fixture_root.cleanup)
        cls.locale = Path(cls.fixture_root.name)
        # Real names and a valid one-pixel DDS exercise both lookup styles.
        # No retail texture, replacement hit or game installation is needed.
        dds = bytearray(132)
        dds[:4] = b'DDS '
        struct.pack_into('<7I', dds, 4, 124, 0x100F, 1, 1, 4, 0, 0)
        struct.pack_into('<8I', dds, 76, 32, 0x41, 0, 32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000)
        struct.pack_into('<I', dds, 108, 0x1000)
        dds[128:] = b'\x11\x22\x33\x80'
        for name in ('1-2-00002214.dds', 'asset-' + 'a' * 64 + '.dds'):
            (cls.locale / name).write_bytes(dds)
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
            if key.startswith('PS2_') or key == 'AT1_GPU_LIVE_TRACE_MS':
                del env[key]
        env['PS2_GPU_SUBMIT_THREAD'] = str(mode)
        if case == 'submission-pressure':
            env['PS2_PRESENT_CAPTURE_DIR'] = str(self.binary.parent)
            env['PS2_PRESENT_CAPTURE_FRAMES'] = '9999'  # armed, never writes a capture in this CPU test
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

    def test_locale_clut_reuse_matches_original_across_formats_writes_and_resets(self):
        base = {k: v for k, v in os.environ.items()
                if not k.startswith('PS2_') and k != 'AT1_GPU_LIVE_TRACE_MS'}
        base['AT1_CLUT_LOCALE'] = str(self.locale)
        fingerprints = []
        for mode in (0, 1, 2):
            # The existing paired observation flags retain real loads as the
            # same-executable reference. Neither flag alone disables reuse.
            for reference, flags in ((False, {}), (False, {'PS2_HITCH_LOG': '20'}),
                                     (False, {'PS2_CLUT_OBSERVE_REUSE': '1'}),
                                     (True, {'PS2_HITCH_LOG': '20', 'PS2_CLUT_OBSERVE_REUSE': '1'})):
                with self.subTest(submit_thread=mode, reference=reference, flags=flags):
                    proc = subprocess.run([str(self.binary), 'clut-locale-reuse'],
                                          env=base | flags | {'PS2_GPU_SUBMIT_THREAD': str(mode)},
                                          capture_output=True, text=True, timeout=40)
                    self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                    result = re.search(r'clut-locale: fingerprint=(\d+) burst_loads=(\d+) '
                                       r'burst_submits=(\d+) burst_reuses=(\d+)', proc.stdout)
                    self.assertIsNotNone(result, proc.stdout)
                    fingerprints.append(result[1])
                    self.assertEqual(tuple(map(int, result.groups()[1:])),
                                     (2047, 3, 0) if reference else (1, 0, 2046), proc.stdout)
                    print(result[0], 'mode=', mode, 'reference=', reference)
        self.assertEqual(len(set(fingerprints)), 1, 'original and reused palettes/consumer output differ')

    def test_513th_actual_clut_cuts_before_load_without_replacing_source(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('clut-budget', mode)

    def test_mixed_native_scene_uses_same_ordered_submit_owner(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('scene-post', mode)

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

    def test_live_submission_bound_before_acquire_and_across_handoff(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('submission-pressure', mode)

    def test_repeat_does_not_submit_pending_guest_work(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('repeat-pending-work', mode)

    def test_live_trace_observes_real_source_finish_in_both_owners(self):
        base = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
        for mode, route in ((0, 'source'), (1, 'source-post'), (2, 'source-post')):
            with self.subTest(submit_thread=mode):
                proc = subprocess.run([str(self.binary), 'live-trace'], text=True, capture_output=True,
                                      env=base | {'AT1_GPU_LIVE_TRACE_MS': '1', 'PS2_GPU_SUBMIT_THREAD': str(mode)}, timeout=40)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertRegex(proc.stderr, rf'\[gpu-live\] phase=finish route={route} context_frame=1 commands=1 indexed_before=0 ms=')


if __name__ == '__main__':
    unittest.main()
