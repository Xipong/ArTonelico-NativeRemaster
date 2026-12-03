"""CPU-only acknowledgement scope test; no GPU SDK library, window or game.

Keep production present(), post::Job/run/loop/drain and the submit handover block.
Replace only unrelated draw/display recording with empty CPU stand-ins. The
separate test_shader_startup.py compiles the complete, unmodified gpu.cpp.
Run through scripts/agent-storage; overrides match test_shader_startup.py.
"""
from __future__ import annotations
from concurrent.futures import ThreadPoolExecutor

import os
from pathlib import Path
import re
import shlex
import subprocess
import unittest
from unittest.mock import patch

PROJECT = Path(__file__).resolve().parents[3]
RUNTIME = Path(os.environ.get('AT1_RUNTIME_ROOT', PROJECT / 'upstream/runtime'))
WGPU = Path(os.environ.get('AT1_WGPU_ROOT', PROJECT / 'native/hal'))
RUNTIME_MOTION_CASES = (
    'slots', 'source-fence', 'draw-fence', 'expired', 'acquire-failure',
    'acquire-expiry', 'acquire-resize', 'completion-poll', 'reset', 'cut', 'epoch-cut',
    'hz120', 'hz144', 'hz165', 'hz200', 'hz240', 'hz360', 'hz360-phase-offset',
)
OLDER_SOURCE_CASES = ('older-acquire-failure', 'older-superseded', 'older-cap', 'older-successor-gate')
RETAINED_VISIBILITY_ROUTES = ((2, 'vulkan'), (2, 'metal'), (0, 'dx12'), (1, 'dx12'))


def scope(source: str, marker: str) -> str:
    start = source.index(marker)
    opening = source.index('{', start)
    # Ignore comments and literals while balancing the C++ scope. Preserve offsets.
    # An apostrophe following a digit or identifier can be a numeric separator.
    masked = re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|(?<!\w)(?:u8|[uUL])?\'(?:\\.|[^\'\\])*\'',
                    lambda m: ' ' * len(m.group()), source[opening:], flags=re.S)
    depth = 0
    for n, char in enumerate(masked):
        depth += (char == '{') - (char == '}')
        if depth == 0:
            return source[start:opening + n + 1]
    raise ValueError('Unbalanced scope: ' + marker)


def presentation_scopes(source: str) -> str:
    submit = scope(source, 'void submit(At1HalTextureView present_view, std::uint64_t present_frame) {')
    handover = scope(submit, 'if (async) {')
    standin = '''void submit(At1HalTextureView present_view, std::uint64_t present_frame) {
    (void)present_frame;
    post::drain();
    g_live_submissions.admit();
    const bool async = post::enabled() && (!present_view || post::g_present_texture);
    const bool card_work = false;
    post::g_presented_async = false;
    const bool measure = false, post_writes = post::mode() == 1;
    const bool post_blit = post::g_blit_pending && post_writes && present_view;
    // Controlled raster boundary; real immutable picture selection and receipt
    // handover/completion remain below. No test treats submit as presentation.
    const auto motion_seal = std::exchange(motion::request,0);
    if (motion_seal) motion::recipe=fake::take_scene(motion_seal,motion::layout);

    const EncodeFrontierTrace *trace = nullptr; // no encoder-frontier instrumentation in this stand-in
    const std::uint64_t trace_frame = 0;
    At1HalEncoder enc = reinterpret_cast<At1HalEncoder>(11);
    g_encoded_window_receipts=present_view ? encode_picture(enc,present_view,g_picture,post::g_blit) : WindowReceipts{};
    ''' + handover + ''' else {
        At1HalCommandBuffer cmd = at1HalEncoderFinish(enc, nullptr);
        g_live_submissions.submit(cmd,"source",present_frame,0,motion_seal);
        at1HalCommandBufferRelease(cmd);
        at1HalEncoderRelease(enc);
        if (!present_view) g_live_submissions.poll();
    }
}'''
    source = source.replace(submit, standin, 1)

    for marker, body in [
        ('void flush_all() {', '{}'),
        ('bool seal_pc_scene(', '''{
            (void)src; (void)rect; (void)blit; (void)source_frame; (void)non_movie_source; (void)target_wide; (void)next_scene_aspect;
            ++fake::seal_calls;
            if(fake::scene_wide) {
                target_wide=*fake::scene_wide;
                if(!target_wide){rect=original_output_rect();blit[5]=rect.width;blit[6]=rect.height;}
            }
            if (fake::stage_scene(source_frame)) return true;
            g_picture.texture_scene=true;
            g_scene_texture.group=reinterpret_cast<At1HalBindGroup>(89);
            if (fake::native_texture_without_motion) {
                g_picture.texture_scene=true; // exact texture seal, no candidate token
                g_scene_texture.texture.encounter_field=fake::encounter_field;
                return true;
            }
            return true;
        }'''),
    ]:
        original = scope(source, marker)
        source = source.replace(original, original[:original.index('{')] + body, 1)
    return source


def presentation_compile_flags(out: Path):
    cxx = shlex.split(os.environ.get('CXX', 'g++'))
    flags = ['-std=c++20', '-O1', '-g', '-ffp-contract=off', '-DPS2_GPU',
             '-ffunction-sections', '-fdata-sections', '-pthread',
             '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
             '-Wno-missing-field-initializers']
    link = ['-Wl,--gc-sections,--wrap=_ZNSt6chrono3_V212steady_clock3nowEv']
    if os.environ.get('AT1_GPU_ACK_SANITIZE') == '1':
        flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
        link += ['-no-pie']
    includes = ['-I' + str(p) for p in (out, RUNTIME / 'runtime/src/render/gpu',
                RUNTIME / 'runtime/src', RUNTIME / 'runtime/include', RUNTIME / 'engine/include',
                PROJECT / 'native', WGPU / 'include')]
    return [*cxx, *flags, *includes], link


def run_presentation_compile(command, *, timeout=180):
    proc = subprocess.run(command, capture_output=True, text=True, timeout=timeout)
    if proc.returncode:
        raise RuntimeError('CPU scope harness compilation failed:\n' + proc.stdout + proc.stderr)


def compile_presentation_support(out: Path):
    # The five negative controls mutate only the generated render scope included
    # by gpu_present_ack_cpu.cpp. Keep the same compile flags and production
    # support sources, but compile the invariant translation units once.
    command, _ = presentation_compile_flags(out)
    sources = (RUNTIME / 'runtime/src/render/gpu/at1_hd_textures.cpp',
               RUNTIME / 'runtime/src/os.cpp', RUNTIME / 'engine/motion_presenter.cpp',
               RUNTIME / 'engine/scene_motion.cpp')

    def compile_one(source):
        obj = out / (source.stem + '.o')
        run_presentation_compile([*command, '-c', str(source), '-o', str(obj)])
        return obj

    with ThreadPoolExecutor(max_workers=4) as pool:
        return list(pool.map(compile_one, sources))


def compile_presentation_fixture(source: str, out: Path, name: str, support=None) -> Path:
    if support is None:
        support = compile_presentation_support(out)
    generated = out / 'gpu_present_scopes.cpp'
    generated.write_text(source)
    host = (RUNTIME / 'host/window.cpp').read_text()
    motion = 'struct WindowMotion' + host.split('struct WindowMotion',1)[1].split('\n#endif',1)[0]
    (out/'gpu_present_window.hpp').write_text(motion+'\n'+scope(host,'void service_gpu_presentation(')+
        '\n'+scope(host,'void service_midpoint_before_native('))
    binary = out / name
    command, link = presentation_compile_flags(out)
    run_presentation_compile([*command, str(PROJECT / 'tests/rendering/presentation/gpu_present_ack_cpu.cpp'),
                              *map(str, support), *link, '-o', str(binary)])
    return binary


def run_presentation_case(binary: Path, mode: int, *args, depth=None):
    env = os.environ.copy()
    for key in ('PS2_PRESENT_FAKE', 'PS2_PRESENT_LOG', 'PS2_HITCH_LOG', 'AT1_FUSE_DX12_SOURCE',
                'AT1_GPU_SUBMISSION_DEPTH_QA', 'AT1_DX12_REPEAT_GRACE'):
        env.pop(key, None)
    env.pop('AT1_VULKAN_EARLY_ACQUIRE_QA', None)
    env.pop('AT1_VULKAN_SOURCE_LEAD_QA', None)
    env.pop('AT1_VULKAN_SOURCE_HANDOFF_QA', None)
    if args and args[0] == 'vulkan-early-acquire':
        env['AT1_VULKAN_EARLY_ACQUIRE_QA'] = '1'
        env['AT1_VULKAN_SOURCE_HANDOFF_QA'] = '1'
    if args and args[0] == 'vulkan-source-lead':
        env['AT1_VULKAN_SOURCE_LEAD_QA'] = '1'
    env['PS2_GPU_SUBMIT_THREAD'] = str(mode)
    if depth is not None:
        env['AT1_GPU_SUBMISSION_DEPTH_QA'] = str(depth)
    try:
        return subprocess.run([str(binary), *args], env=env, capture_output=True, text=True, timeout=20)
    except subprocess.TimeoutExpired as exc:
        # TimeoutExpired carries bytes even with text=True. Report the failing
        # mode and the child output in the portable runner's JUnit diagnostics.
        output = b'\n'.join(part for part in (exc.stdout, exc.stderr) if part)
        details = output.decode(errors='replace')
        raise AssertionError(f'presentation case {args or ("default",)} timed out in mode {mode}\n{details}') from None


class GPUPresentAcknowledgementCPU(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        out = os.environ.get('AGENT_OUT_DIR')
        if not out:
            raise RuntimeError('Run through scripts/agent-storage: AGENT_OUT_DIR required')
        out = Path(out)
        source = (RUNTIME / 'runtime/src/render/gpu/gpu.cpp').read_text()
        support = compile_presentation_support(out)
        directory = out / 'gpu-present-ack'
        directory.mkdir()
        cls.binary = compile_presentation_fixture(presentation_scopes(source), directory,
                                                  'gpu-present-ack', support)

    def run_case(self, binary, mode, *args):
        return run_presentation_case(binary, mode, *args)

    def test_sync_and_both_async_write_modes(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                proc = self.run_case(self.binary, mode)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('GPU presentation acknowledgement CPU: PASS', proc.stdout)
                print(proc.stdout.strip())

    def test_late_sources_keep_their_deadline_on_real_host_and_submit_owners(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                proc = self.run_case(self.binary, mode, 'slow-motion')
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('40/60/80 ms: no late midpoint hold; source ACK, recovery and cut PASS', proc.stdout)
                self.assertIn('spare midpoint: completed exact fence, one native turn, canonical deadline unchanged PASS', proc.stdout)
                self.assertIn('nominal motion: exact original precedes an eligible next source PASS', proc.stdout)

    def test_older_original_leaves_the_successor_its_own_turn(self):
        for mode in (0, 1, 2):
            for scenario in OLDER_SOURCE_CASES:
                with self.subTest(submit_thread=mode, scenario=scenario):
                    proc = self.run_case(self.binary, mode, 'slow-motion', scenario)
                    self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                    self.assertIn(f"overlapping seals: {scenario} cannot take successor's turn PASS", proc.stdout)

    def test_due_canonical_worker_turn_preserves_the_exact_source(self):
        proc = self.run_case(self.binary, 2, 'canonical-worker-turn')
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn('canonical worker turn: nonblocking ingress, wake, exact ACK PASS', proc.stdout)

    def test_vulkan_fifo_acquire_releases_render_owner_until_the_exact_drawable(self):
        for scenario in ('vulkan-fifo-acquire', 'vulkan-fifo-acquire-resize',
                         'vulkan-fifo-acquire-older', 'vulkan-fifo-acquire-reset'):
            with self.subTest(scenario=scenario):
                proc = self.run_case(self.binary, 0, scenario)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('independent queue, exact ACK and drawable retirement PASS', proc.stdout)

    def test_vulkan_fifo_acquire_preserves_native_motion_turns(self):
        proc = self.run_case(self.binary, 0, 'runtime-motion', 'hz240-vulkan-fifo')
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn('native runtime motion hz240-vulkan-fifo: PASS', proc.stdout)

    def test_clocked_win32_vulkan_originals_preserve_cadence_during_acquire(self):
        proc = self.run_case(self.binary, 0, 'clocked-originals-win32-vulkan')
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn('clocked Win32 Vulkan FIFO: acquire delay preserves all three source turns PASS', proc.stdout)

    def test_early_win32_vulkan_acquire_preserves_admission_and_retirement(self):
        for scenario in ('due', 'late', 'resize', 'credit', 'epoch'):
            with self.subTest(scenario=scenario):
                proc = self.run_case(self.binary, 0, 'vulkan-early-acquire', scenario)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('Vulkan early acquire:', proc.stdout)

    def test_device_loss_during_worker_acquire_fails_its_exact_source(self):
        proc = self.run_case(self.binary, 0, 'vulkan-fifo-acquire-device-lost')
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn('terminal device loss', proc.stderr)
        self.assertEqual(re.findall(r'terminal source ACK (\d+) (\d+)', proc.stderr), [('140', '0')])

    def test_vulkan_source_lead_shows_only_exact_sealed_originals(self):
        proc = self.run_case(self.binary, 0, 'vulkan-source-lead')
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn('Vulkan source lead: exact early ACK, nominal wait and stale drawable PASS', proc.stdout)

    def test_worker_timing_is_opt_in(self):
        for enabled in (False, True):
            with self.subTest(enabled=enabled), patch.dict(os.environ):
                os.environ.pop('PS2_GPU_WGPU_TIME', None)
                if enabled:
                    os.environ['PS2_GPU_WGPU_TIME'] = '300'
                proc = self.run_case(self.binary, 2, 'canonical-worker-turn')
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                pattern = r'worker jobs=[1-9][0-9]*\b' if enabled else r'worker jobs=0\b'
                self.assertRegex(proc.stdout, pattern)

    def test_bounded_trace_identifies_the_submission_that_blocks_a_source(self):
        with patch.dict(os.environ, {'AT1_RENDER_TAIL_TRACE': '100:101'}):
            proc = run_presentation_case(self.binary, 0, 'submission-index', depth=2)
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        receipt = re.search(r'waited fence=(\d+) epoch=(\d+)', proc.stdout)
        self.assertIsNotNone(receipt, proc.stdout)
        fence, epoch = receipt.groups()
        self.assertIn(f'kind=submission-index frame=100 a={fence} b={epoch} ', proc.stderr)
        self.assertIn(f'kind=oldest-fence-index frame=101 a={fence} b={epoch} ', proc.stderr)

    def test_clocked_originals_keep_their_deadlines_and_fifo(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                proc = self.run_case(self.binary, mode, 'clocked-originals')
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('immutable FIFO, exact deadlines and retirement PASS', proc.stdout)

    def test_held_transport_keeps_exact_hud_and_stages_future_pair(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                proc = self.run_case(self.binary, mode, 'held-transport')
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('exact HUD, ordered original ACKs and future-pair isolation PASS', proc.stdout)

    def test_held_prequeue_submits_before_its_exact_composite(self):
        for scenario, receipt in (
            ('held-prequeue', 'long record, early spare submit and exact composite PASS'),
            ('held-prequeue-short', 'short runway preserves both originals PASS'),
            ('held-prequeue-owner', 'native owner releases before exact ready wake and submit PASS'),
        ):
            with self.subTest(scenario=scenario):
                with patch.dict(os.environ, {'AT1_MOTION_PRESENT_TRACE':'2001:2004',
                                            'AT1_MOTION_PARALLEL_FINISH_QA':'0'}):
                    proc = self.run_case(self.binary, 2, scenario)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn(f'held prequeue: {receipt}', proc.stdout)

    def test_parallel_motion_leaves_room_for_mandatory_sources(self):
        for scenario in ('held-producer-pressure','held-native-pressure'):
            with self.subTest(scenario=scenario):
                with patch.dict(os.environ, {'AT1_MOTION_PRESENT_TRACE':'2001:2004'}):
                    os.environ.pop('AT1_MOTION_PARALLEL_FINISH_QA',None)
                    os.environ.pop('AT1_MOTION_RESERVE_HELD_QA',None)
                    proc = self.run_case(self.binary, 2, scenario)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('source priorities and both exact originals PASS', proc.stdout)

    def test_parallel_followup_preserves_intervening_source_runway(self):
        for scenario, receipt in (('held-source-pressure','declined warm follow-up'),('held-source-room','two interiors')):
            with self.subTest(scenario=scenario):
                with patch.dict(os.environ, {'AT1_MOTION_PRESENT_TRACE':'2001:2004','AT1_MOTION_PARALLEL_FINISH_QA':'1',
                                            'AT1_MOTION_RESERVE_HELD_QA':'0'}):
                    proc = self.run_case(self.binary, 2, scenario)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn(f'held source runway: {receipt} and exact B PASS', proc.stdout)

    def test_source_ledger_distinguishes_composite_and_retained_success(self):
        for scenario, reason in (('held-source-pressure','retire-successor-due'),
                                 ('held-source-room','retire-held-composite')):
            with self.subTest(scenario=scenario):
                with patch.dict(os.environ, {'AT1_HELD_SOURCE_LEDGER':'2001:2003','AT1_MOTION_PARALLEL_FINISH_QA':'1',
                                            'AT1_MOTION_RESERVE_HELD_QA':'0'}):
                    proc = self.run_case(self.binary, 2, scenario)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn(f'[source-ledger] frame=2002 phase={reason} related=2003', proc.stderr)
                self.assertNotIn('[source-ledger] frame=2002 phase=ack-shown', proc.stderr)
                self.assertIn('[source-ledger] frame=2003 phase=retained-attempt', proc.stderr)
                self.assertRegex(proc.stderr, r'frame=2003 phase=surface-(inline|post) ')
                self.assertIn('[source-ledger] frame=2003 phase=ack-shown', proc.stderr)
                self.assertNotIn('[source-ledger] frame=2004 ', proc.stderr)
                self.assertRegex(proc.stderr, r'\[source-ledger-end\] records=[1-9][0-9]* omitted=0')

    def test_reserving_exact_h_keeps_ordinary_sources_and_faster_motion(self):
        scenarios=('reserve-h','reserve-h-retry','reserve-h-overlay','reserve-no-h','reserve-no-b',
                   'reserve-native-pressure','held-source-room')
        for scenario in scenarios:
            with self.subTest(scenario=scenario):
                with patch.dict(os.environ, {'AT1_MOTION_PRESENT_TRACE':'2001:2004'}):
                    os.environ.pop('AT1_MOTION_PARALLEL_FINISH_QA',None)
                    os.environ.pop('AT1_MOTION_RESERVE_HELD_QA',None)
                    proc = self.run_case(self.binary, 2, scenario)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                if scenario=='held-source-room':
                    self.assertIn('two interiors and exact B PASS',proc.stdout)
                    continue
                self.assertIn('reserved exact H: ordinary B and exact accounting PASS',proc.stdout)

    def test_motion_without_typed_author_preserves_source_ack_and_deadline(self):
        for mode in (0, 2):
            with self.subTest(submit_thread=mode):
                proc = self.run_case(self.binary, mode, 'uncaptured-source')
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('uncaptured world source: three paced original ACKs PASS', proc.stdout)
        for scenario in ('motion-no-candidate', 'clocked-fused'):
            with self.subTest(scenario=scenario):
                proc = self.run_case(self.binary, 2, scenario)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('source without motion candidate: exact original ACK PASS', proc.stdout)
                if scenario == 'clocked-fused':
                    self.assertIn('source lock: fused and retained exact deadline PASS', proc.stdout)

    def test_expired_vulkan_drawable_follows_original_admission_at_depth_two(self):
        for mode in (0, 1, 2):
            for scenario in ('acquire-cross-source', 'acquire-cross-capped', 'acquire-expiry'):
                with self.subTest(submit_thread=mode, scenario=scenario):
                    proc = run_presentation_case(self.binary, mode, 'runtime-motion', scenario, depth=2)
                    self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                    self.assertIn(f'native runtime motion {scenario}: PASS', proc.stdout)

    def test_depth_four_preserves_motion_fences_and_source_acks(self):
        for mode in (0, 1, 2):
            for scenario in ('source-fence', 'draw-fence', 'completion-poll', 'reset', 'acquire-failure',
                             'acquire-resize'):
                with self.subTest(submit_thread=mode, scenario=scenario):
                    proc = run_presentation_case(self.binary, mode, 'runtime-motion', scenario, depth=4)
                    self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                    self.assertIn(f'native runtime motion {scenario}: PASS', proc.stdout)
            proc = run_presentation_case(self.binary, mode, 'slow-motion', depth=4)
            self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
            self.assertIn('spare midpoint: completed exact fence, one native turn, canonical deadline unchanged PASS', proc.stdout)
            proc = run_presentation_case(self.binary, mode, 'lose-on-oldest-fence', depth=4)
            self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
            self.assertIn('terminal source ACK 99 0', proc.stderr)

    def test_idle_repeats_preserve_source_ownership_and_last_queue_credit(self):
        for mode, backend in RETAINED_VISIBILITY_ROUTES:
            for depth in (None, 4):
                with self.subTest(submit_thread=mode, backend=backend, depth=depth):
                    proc = run_presentation_case(self.binary, mode, 'retained-visibility', backend, depth=depth)
                    self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

    def test_source_retention_handles_duplicate_skipped_and_rewound_frames(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                proc = self.run_case(self.binary, mode, 'source-history')
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('source retention: duplicate, skipped, rewind, progressive and reset PASS', proc.stdout)

    def test_parallel_finish_retires_one_complete_ordered_ticket(self):
        result = run_presentation_case(self.binary, 0, 'parallel-finish')
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('atomic submit, partial failure and expiry PASS', result.stdout)

    def test_multiple_confirmed_holds_preserve_each_source_receipt_at_supported_rates(self):
        for hz in (120, 144, 165, 200, 240, 360):
            with self.subTest(hz=hz):
                proc = self.run_case(self.binary, 2, 'held-chain', str(hz), '0', '0')
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('ordered HUDs, exact B and bounded horizon PASS', proc.stdout)
        for hz in (120, 240):
            with self.subTest(prequeue=hz):
                proc = self.run_case(self.binary, 2, 'held-chain', str(hz), '0', '1')
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        proc = self.run_case(self.binary, 2, 'held-chain', '360', '1', '0')
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

    def test_optional_dx12_finish_does_not_block_canonical_sources(self):
        for mode in (0, 2):
            with self.subTest(submit_thread=mode):
                with patch.dict(os.environ, {'AT1_MOTION_PRESENT_TRACE': '104:110'}):
                    proc = self.run_case(self.binary, mode, 'optional-finish')
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('late disposal, canonical progress, exact in-window queue and ACK PASS', proc.stdout)

    def test_returned_device_loss_retires_exact_source_negatively(self):
        for mode in (0, 1, 2):
            for where in ('lose-on-submit', 'lose-on-present', 'lose-on-acquire', 'lose-on-retained-acquire',
                          'lose-on-view', 'lose-on-retained-view', 'lose-on-oldest-fence'):
                with self.subTest(submit_thread=mode, error=where):
                    proc = self.run_case(self.binary, mode, where)
                    self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
                    self.assertEqual([line for line in proc.stderr.splitlines() if line.startswith('terminal source ACK')],
                                     ['terminal source ACK 99 0'])
                    self.assertIn('terminal device loss', proc.stderr)

    def test_surface_error_without_callback_never_discards_or_acks_success(self):
        for mode in (0, 1, 2):
            for where in ('surface-error', 'retained-surface-error'):
                with self.subTest(submit_thread=mode, error=where):
                    proc = self.run_case(self.binary, mode, where)
                    self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
                    self.assertEqual([line for line in proc.stderr.splitlines() if line.startswith('terminal source ACK')],
                                     ['terminal source ACK 99 0'])
                    self.assertIn('terminal surface present failure', proc.stderr)
                    self.assertNotIn('invalid post-error discard', proc.stderr)
                    self.assertNotIn('device lost reason', proc.stderr)

    def test_fatal_callback_cannot_teardown_live_game_threads(self):
        proc = self.run_case(self.binary, 0, 'fatal-callback')
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn('[gpu] fatal error', proc.stderr)
        self.assertIn('host retained complete terminal line', proc.stdout)
        self.assertNotIn('ran live-thread shutdown handlers', proc.stderr)


if __name__ == '__main__':
    unittest.main()
