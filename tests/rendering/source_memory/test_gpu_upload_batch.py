"""Actual gpu.cpp upload/cache/submit/readback code, fake WebGPU C API only.

No GPU library, game, shader compiler or window is linked/launched. The fixture
includes the production software GS address/pixel helpers for the VRAM oracle;
the native scene and source-memory GPU boundaries are observed, not rendered. Run via
scripts/agent-storage; AT1_RUNTIME_ROOT/AT1_WGPU_ROOT override shared discovery.
"""
from __future__ import annotations

import os
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile
import unittest

PROJECT = Path(__file__).resolve().parents[3]
RUNTIME = Path(os.environ.get('AT1_RUNTIME_ROOT', PROJECT / 'upstream/runtime'))
WGPU = Path(os.environ.get('AT1_WGPU_ROOT', PROJECT / 'third_party/webgpu-headers'))


class GPUUploadBatchCPU(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        out = os.environ.get('AGENT_OUT_DIR')
        if not out:
            raise RuntimeError('Run through scripts/agent-storage: AGENT_OUT_DIR required')
        cls.binary = Path(out) / 'gpu-upload-batch-cpu'
        flags = ['-std=c++20', '-O1', '-g', '-ffp-contract=off', '-DPS2_GPU', '-DAT1_FIXTURE_REAL_QUEUE',
                 '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                 '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
                 '-Wno-missing-field-initializers', '-pthread']
        if os.environ.get('AT1_GPU_UPLOAD_SANITIZE') == '1':
            flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
        cmd = [*shlex.split(os.environ.get('CXX', 'clang++')), *flags,
               '-I' + str(RUNTIME / 'runtime/src'), '-I' + str(RUNTIME / 'runtime/include'),
               '-I' + str(RUNTIME / 'engine/include'), '-I' + str(PROJECT / 'native'),
               '-I' + str(WGPU / 'include'), str(PROJECT / 'tests/gpu_upload_batch_cpu.cpp'),
               str(RUNTIME / 'runtime/src/gs/gpu/at1_hd_textures.cpp'),
               str(RUNTIME / 'runtime/src/gs/queue.cpp'),
               '-o', str(cls.binary)]
        proc = subprocess.run(cmd, capture_output=True, text=True, timeout=180)
        if proc.returncode:
            raise RuntimeError('CPU harness compilation failed:\n' + proc.stdout + proc.stderr)
        # The CLUT witnesses need a locale-only resolver, not shipped game art.
        # Real source pixels and palettes are supplied by the C++ fixture; these
        # valid DDS files deliberately use unrelated replacement content keys.
        cls.locale_directory = tempfile.TemporaryDirectory(prefix='clut-locale-', dir=cls.binary.parent)
        cls.addClassCleanup(cls.locale_directory.cleanup)
        cls.locale = Path(cls.locale_directory.name)
        header = bytearray(128)
        header[:4] = b'DDS '
        struct.pack_into('<7I', header, 4, 124, 0x100F, 1, 1, 4, 0, 0)
        struct.pack_into('<8I', header, 76, 32, 0x41, 0, 32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000)
        struct.pack_into('<I', header, 108, 0x1000)
        for name in ('0000000000000001-0000000000000000-00001dd3.dds', 'asset-' + 'a' * 64 + '.dds'):
            (cls.locale / name).write_bytes(header + b'\x03\x05\x07\x80')

    def run_case(self, case, mode=0, *, clut_budget=None, depth=None):
        env = os.environ.copy()
        for key in list(env):
            if key.startswith('PS2_') or key in ('AT1_GPU_LIVE_TRACE_MS', 'AT1_CLUT_SUBMIT_LOADS_QA',
                                                'AT1_GPU_SUBMISSION_DEPTH_QA', 'AT1_PACKED_CLUT_FRONT_QA',
                                                'AT1_PACKED_CLUT_SCENE_QA', 'AT1_SCENE_PREFIX_POST_QA',
                                                'AT1_SCENE_ENCODER_COALESCE_QA', 'AT1_SCENE_SUFFIX_PREFINISH_QA'):
                del env[key]
        env['PS2_GPU_SUBMIT_THREAD'] = str(mode)
        if depth is not None:
            env['AT1_GPU_SUBMISSION_DEPTH_QA'] = str(depth)
        if clut_budget is not None:
            env['AT1_CLUT_SUBMIT_LOADS_QA'] = clut_budget
        if case in ('submission-pressure', 'scene-chunk-capture'):
            env['PS2_PRESENT_CAPTURE_DIR'] = str(self.binary.parent)
            env['PS2_PRESENT_CAPTURE_FRAMES'] = '9999'  # armed, never writes a capture in this CPU test
        if case == 'scene-chunk':
            env['AT1_SCENE_PREFIX_POST_QA'] = '0'
        proc = subprocess.run([str(self.binary), case], env=env,
                              capture_output=True, text=True, timeout=40)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn('GPU upload batching CPU: PASS', proc.stdout)
        print(proc.stdout.strip())

    def test_1120_small_uploads_preserve_all_pixels_across_repeated_frames(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('bulk', mode)

    def test_variable_size_uploads_own_bytes_under_sustained_staging_pressure(self):
        self.run_case('ring')

    def test_repeated_changed_and_reset_textures_reach_gpu_and_late_consumers(self):
        self.run_case('resident-images')

    def test_unaligned_copy_and_texture_footprints_include_the_last_physical_page(self):
        self.run_case('rendered-pages')

    def test_rendered_texture_pages_follow_unaligned_bases_and_vram_wrap(self):
        self.run_case('rendered-image-pages')

    def test_aliased_uploads_preserve_authored_pixels_under_adversarial_scheduling(self):
        self.run_case('hazards')

    def test_ambiguous_image_invalidates_both_texture_shadows(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('image-shadow', mode)

    def test_ambiguous_local_copy_invalidates_both_texture_shadows(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('copy-shadow', mode)

    def test_physical_wrap_preserves_exact_texture_shadows_but_multiwrap_refuses(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('physical-wrap-shadow', mode)

    def test_per_frame_aspect_sentinel_4_3_and_16_9(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('aspect', mode)

    def test_palette_reload_preserves_raw_entries_and_ordered_consumers(self):
        self.run_case('clut-reuse')

    def test_palette_observation_reports_work_without_changing_consumed_pixels(self):
        base = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
        base['AT1_CLUT_BATCH_REFERENCE'] = '1'
        base['AT1_CLUT_LOCALE'] = str(self.locale)
        hitch = {'PS2_HITCH_LOG': '20'}
        opt_in = {'PS2_CLUT_OBSERVE_REUSE': '1'}
        for enabled, flags in ((False, hitch), (False, opt_in), (True, hitch | opt_in)):
            proc = subprocess.run([str(self.binary), 'clut-locale-observe'], env=base | flags,
                                  capture_output=True, text=True, timeout=40)
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            reports = [line for line in proc.stderr.splitlines() if line.startswith('[hitch-clut]')]
            if enabled:
                self.assertTrue(reports, proc.stderr)
                self.assertRegex(reports[0], r'submit_epoch=\d+ clut_loads=\d+ would_reuse=\d+ trigger_would_reuse=[01] full_ms=')
                print(reports[0])
            else:
                self.assertFalse(reports, proc.stderr)

    def test_repeated_locale_palettes_preserve_both_original_consumers(self):
        env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_') and k != 'AT1_CLUT_BATCH_REFERENCE'}
        env['AT1_CLUT_LOCALE'] = str(self.locale)
        proc = subprocess.run([str(self.binary), 'clut-locale-observe'], env=env,
                              capture_output=True, text=True, timeout=40)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn('retained palette across 513 requests', proc.stdout)

    def test_palette_pressure_preserves_pending_draw_and_source_identity(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('clut-budget', mode)

    def test_palette_stream_survives_catalogue_replacement(self):
        base = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'AT1_CLUT_'))}
        for mode in (0, 1, 2):
            for branch in ('locale', 'native'):
                for budget in (None, '96'):
                    with self.subTest(submit_thread=mode, branch=branch, budget=budget):
                        env = base | {'AT1_CLUT_LOCALE': str(self.locale), 'PS2_GPU_SUBMIT_THREAD': str(mode)}
                        if budget:
                            env['AT1_CLUT_SUBMIT_LOADS_QA'] = budget
                        proc = subprocess.run([str(self.binary), f'clut-bind-budget-{branch}'], env=env,
                                              capture_output=True, text=True, timeout=40)
                        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                        self.assertIn('palette pixels survived catalogue replacement', proc.stdout)

    def test_palette_budget_options_preserve_alias_reads_and_source_ack(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('clut-budget-96', mode, clut_budget='96')
        self.run_case('clut-budget', clut_budget='96x')

    def test_recording_options_preserve_draws_across_source_mutation(self):
        base = {k: v for k, v in os.environ.items()
                if not k.startswith('PS2_') and k not in (
                    'AT1_SCENE_PREFIX_POST_QA', 'AT1_SCENE_ENCODER_COALESCE_QA', 'AT1_SCENE_SUFFIX_PREFINISH_QA')}
        for mode in (0, 1, 2):
            for option, case in (
                ('AT1_SCENE_PREFIX_POST_QA', 'scene-prefix-post'),
                ('AT1_SCENE_PREFIX_POST_QA', 'scene-chunk-overlap'), # packed upload and immediate mutation
                ('AT1_SCENE_ENCODER_COALESCE_QA', 'scene-prefix-coalesced'),
            ):
                with self.subTest(mode=mode, option=option):
                    proc = subprocess.run([str(self.binary), case],
                        env=base | {'PS2_GPU_SUBMIT_THREAD': str(mode), option: '1'},
                        capture_output=True, text=True, timeout=40)
                    self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                    self.assertIn('GPU upload batching CPU: PASS', proc.stdout)
                    print(proc.stdout.strip())

    def test_delayed_or_failed_recording_keeps_source_receipts_truthful(self):
        base = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')
                and k != 'AT1_SCENE_ENCODER_COALESCE_QA'}
        base.update(AT1_SCENE_PREFIX_POST_QA='1', AT1_SCENE_SUFFIX_PREFINISH_QA='1')
        for mode in (0, 1, 2):
            for case in ('scene-suffix-prefinish', 'scene-suffix-null'):
                with self.subTest(mode=mode, case=case):
                    proc = subprocess.run([str(self.binary), case],
                        env=base | {'PS2_GPU_SUBMIT_THREAD': str(mode)},
                        capture_output=True, text=True, timeout=40)
                    self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                    self.assertIn('GPU upload batching CPU: PASS', proc.stdout)
                    print(proc.stdout.strip())

    def test_delayed_scene_completion_presents_exact_viewport_and_source_once(self):
        base = {k: v for k, v in os.environ.items()
                if not k.startswith('PS2_') and k not in
                ('AT1_SCENE_ENCODER_COALESCE_QA', 'AT1_SCENE_PREFIX_POST_QA')}
        for mode in (1, 2):
            for finish in (False, True):
                case = 'scene-surface-prefinish' if finish else 'scene-surface-overlap'
                with self.subTest(mode=mode, finish=finish):
                    proc = subprocess.run([str(self.binary), case], env=base | {
                        'PS2_GPU_SUBMIT_THREAD': str(mode), 'AT1_SCENE_SUFFIX_PREFINISH_QA': str(int(finish)),
                    }, capture_output=True, text=True, timeout=40)
                    self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                    self.assertIn('GPU upload batching CPU: PASS', proc.stdout)

    def test_following_source_keeps_its_predecessor_palette_under_delayed_completion(self):
        for mode in (1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('prepare-next-source', mode)

    def test_scene_work_respects_live_submission_limit_and_preserves_results(self):
        for mode in (0, 1, 2):
            for depth in (2, 3, 4):
                with self.subTest(submit_thread=mode, depth=depth):
                    self.run_case('scene-prefix-pressure', mode, depth=depth)

    def test_mixed_native_scene_reads_the_authored_source_version(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('scene-post', mode)

    def test_scene_recording_preserves_shared_buffer_lifetime_and_final_pixels(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('scene-chunk', mode)
                self.run_case('scene-chunk-overlap', mode)
                self.run_case('scene-chunk-capture', mode)

    def test_alias_clut_partial_image_copy_and_readback_order(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('ordering', mode)

    def test_wrapped_texture_reader_precedes_later_low_address_upload(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('wrapped-reader-order', mode)

    def test_wrapped_texture_color_and_depth_draws_reach_the_renderer(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('wrapped-feedback', mode)

    def test_wrapped_draw_reads_prior_color_and_depth_results(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('wrapped-draw-order', mode)

    def test_scaled_readback_preserves_bytes_and_async_request_lifecycle(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('readback', mode)

    def test_profiling_preserves_scaled_readback_results(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('readback-profile', mode)

    def test_live_submission_bound_before_acquire_and_across_handoff(self):
        for mode in (0, 1, 2):
            for depth in (None, 3, 4):
                with self.subTest(submit_thread=mode, depth=depth):
                    self.run_case('submission-pressure', mode, depth=depth)

    def test_repeat_does_not_submit_pending_guest_work(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                self.run_case('repeat-pending-work', mode)

    def test_live_trace_reports_finished_source_work_in_all_modes(self):
        base = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                proc = subprocess.run([str(self.binary), 'live-trace'], text=True, capture_output=True,
                                      env=base | {'AT1_GPU_LIVE_TRACE_MS': '1', 'PS2_GPU_SUBMIT_THREAD': str(mode)}, timeout=40)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertRegex(proc.stderr, r'\[gpu-live\] phase=finish route=\S+ context_frame=1 commands=\d+ indexed_before=\d+ ms=')

    def test_route_defers_worker_finish_without_inline_output(self):
        base = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
        env = base | {'AT1_GPU_LIVE_TRACE_MS': '1', 'AT1_SOURCE_ACK_ROUTE': '1', 'PS2_GPU_SUBMIT_THREAD': '2'}
        proc = subprocess.run([str(self.binary), 'live-trace'], text=True, capture_output=True, env=env, timeout=40)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertNotIn('[gpu-live]', proc.stderr)
        self.assertRegex(proc.stderr, r'\[route-step\] phase=finish route=\S+ frame=1 commands=\d+ queued=\d+ begin=\d+ end=\d+')
        self.assertRegex(proc.stderr, r'\[route-steps\] records=[1-9]\d* dropped=0')

    def test_live_trace_reports_native_scene_work_in_all_modes(self):
        base = {k: v for k, v in os.environ.items() if not k.startswith('PS2_') and k not in
                ('AT1_SOURCE_ACK_ROUTE', 'AT1_SCENE_PREFIX_POST_QA', 'AT1_SCENE_ENCODER_COALESCE_QA',
                 'AT1_SCENE_SUFFIX_PREFINISH_QA')}
        for mode in (0, 1, 2):
            for inline in (False, True):
                with self.subTest(submit_thread=mode, inline=inline):
                    env = base | {'AT1_GPU_LIVE_TRACE_MS': '1', 'PS2_GPU_SUBMIT_THREAD': str(mode)}
                    if inline:
                        env['AT1_SCENE_PREFIX_POST_QA'] = '0'
                    case = 'scene-chunk-trace' if inline else 'scene-chunk-default-trace'
                    proc = subprocess.run([str(self.binary), case], env=env, text=True, capture_output=True, timeout=40)
                    self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                    self.assertRegex(proc.stderr, r'\[gpu-live\] phase=finish route=\S+ context_frame=1 commands=\d+ indexed_before=\d+ ms=')


if __name__ == '__main__':
    unittest.main()
