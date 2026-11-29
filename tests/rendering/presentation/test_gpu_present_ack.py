"""CPU-only acknowledgement scope test; no GPU SDK library, window or game.

Keep production present(), post::Job/run/loop/drain and the submit handover block.
Replace only unrelated draw/display recording with empty CPU stand-ins. The
separate test_shader_startup.py compiles the complete, unmodified gpu.cpp.
Run through scripts/agent-storage; overrides match test_shader_startup.py.
"""
from __future__ import annotations

import os
from pathlib import Path
import re
import shlex
import subprocess
import unittest
from unittest.mock import patch

PROJECT = Path(__file__).resolve().parents[3]
RUNTIME = Path(os.environ.get('AT1_RUNTIME_ROOT', PROJECT / 'upstream/runtime'))
WGPU = Path(os.environ.get('AT1_WGPU_ROOT', PROJECT / 'tests/vendor/wgpu-native'))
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
    submit = scope(source, 'void submit(WGPUTextureView present_view, std::uint64_t present_frame, ReadbackCopy readback) {')
    handover = scope(submit, 'if (async) {')
    standin = '''void submit(WGPUTextureView present_view, std::uint64_t present_frame, ReadbackCopy readback) {
    (void)present_frame;
    const rb::Token profile{};
    if (readback.source) throw std::runtime_error("unexpected readback in presentation-only fixture");
    post::drain();
    g_live_submissions.admit();
    const bool async = post::enabled() && (!present_view || post::g_present_texture);
    const bool card_work = false;
    post::g_presented_async = false;
    const bool measure = false, post_writes = post::mode() == 1;
    // No native prefix is recorded, so only the final owner can upload.
    constexpr bool overlap_prefixes = false;
    const struct { bool deferred_upload; unsigned submitted; } chunk_state{post_writes,0};
    SceneMotionOutput::Commands finished_suffix;
    const bool post_blit = post::g_blit_pending && post_writes && present_view;
    // Controlled raster boundary; real immutable picture selection and receipt
    // handover/completion remain below. No test treats submit as presentation.
    const auto motion_seal = std::exchange(motion::request,0);
    if (motion_seal) motion::recipe=fake::take_scene(motion_seal,motion::layout);
    const std::uint64_t resident_skipped = 0; // no resident texture work encoded
    const std::uint64_t hse_submission = 0; // no raster owner in this stand-in

    const EncodeFrontierTrace *trace = nullptr; // no encoder-frontier instrumentation in this stand-in
    const std::uint64_t trace_frame = 0;
    WGPUCommandEncoder enc = reinterpret_cast<WGPUCommandEncoder>(11);
    g_encoded_window_receipts=present_view ? encode_picture(enc,present_view,g_picture,post::g_blit) : WindowReceipts{};
    ''' + handover + ''' else {
        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
        g_live_submissions.submit(cmd,"source",present_frame,0,motion_seal);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
        if (!present_view) g_live_submissions.poll();
    }
}'''
    source = source.replace(submit, standin, 1)
    source = source.replace(scope(source, 'void hse_submitted('),
                            'void hse_submitted(std::uint64_t serial) { if(serial) std::abort(); }', 1)

    for marker, body in [
        ('void drain() {', '{ ++fake::drain_calls; ' + scope(source, 'void drain() {').split('{', 1)[1]),
        ('void flush_all() {', '{}'),
        ('bool seal_pc_scene(', '''{
            (void)src; (void)rect; (void)blit; (void)source_frame; (void)non_movie_source; (void)target_wide; (void)classic_stamp; (void)next_scene_aspect;
            // Scene resources are consumed only by the recording bodies omitted here.
            (void)g_scene_group; (void)g_scene_pixels; (void)g_scene_capacity;
            if (fake::stage_scene(source_frame)) return true;
            if (fake::native_texture_without_motion) {
                g_picture.texture_scene=true; // exact texture seal, no candidate token
                g_scene_texture.texture.encounter_field=fake::encounter_field;
                return true;
            }
            return fake::scene_promoted;
        }'''),
        ('std::uint32_t display_params(const DisplaySource &src, std::uint32_t scratch_at) {', '{ (void)src; (void)scratch_at; return 0; }'),
        ('void push_display(const DisplaySource &src, std::uint32_t param) {', '{ (void)src; (void)param; ++fake::display_calls; }'),
    ]:
        original = scope(source, marker)
        source = source.replace(original, original[:original.index('{')] + body, 1)
    return source


def compile_presentation_fixture(source: str, out: Path, name: str) -> Path:
    generated = out / 'gpu_present_scopes.cpp'
    generated.write_text(source)
    host = (RUNTIME / 'host/window.cpp').read_text()
    motion = 'struct WindowMotion' + host.split('struct WindowMotion',1)[1].split('\n#endif',1)[0]
    (out/'gpu_present_window.hpp').write_text(motion+'\n'+scope(host,'void service_gpu_presentation(')+
        '\n'+scope(host,'void service_midpoint_before_native('))
    binary = out / name
    flags = ['-std=c++20', '-O1', '-g', '-ffp-contract=off', '-DPS2_GPU',
             '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections,--wrap=_ZNSt6chrono3_V212steady_clock3nowEv',
             '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
             '-Wno-missing-field-initializers', '-pthread']
    if os.environ.get('AT1_GPU_ACK_SANITIZE') == '1':
        flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
    cmd = [*shlex.split(os.environ.get('CXX', 'clang++')), *flags,
           '-I' + str(out), '-I' + str(RUNTIME / 'runtime/src/gs/gpu'),
           '-I' + str(RUNTIME / 'runtime/src'), '-I' + str(RUNTIME / 'runtime/include'),
           '-I' + str(RUNTIME / 'engine/include'), '-I' + str(PROJECT / 'native'),
           '-I' + str(WGPU / 'include'), str(PROJECT / 'tests/rendering/presentation/gpu_present_ack_cpu.cpp'),
           str(RUNTIME / 'runtime/src/gs/gpu/at1_hd_textures.cpp'),
           str(RUNTIME / 'runtime/src/os.cpp'), str(RUNTIME / 'engine/motion_presenter.cpp'),
           str(RUNTIME / 'engine/scene_motion.cpp'),
           '-o', str(binary)]
    proc = subprocess.run(cmd, capture_output=True, text=True, timeout=180)
    if proc.returncode:
        raise RuntimeError('CPU scope harness compilation failed:\n' + proc.stdout + proc.stderr)
    return binary


def run_presentation_case(binary: Path, mode: int, *args, depth=None):
    env = os.environ.copy()
    for key in ('PS2_PRESENT_FAKE', 'PS2_PRESENT_LOG', 'PS2_HITCH_LOG', 'AT1_FUSE_DX12_SOURCE',
                'AT1_GPU_SUBMISSION_DEPTH_QA'):
        env.pop(key, None)
    env['PS2_GPU_SUBMIT_THREAD'] = str(mode)
    if depth is not None:
        env['AT1_GPU_SUBMISSION_DEPTH_QA'] = str(depth)
    return subprocess.run([str(binary), *args], env=env, capture_output=True, text=True, timeout=20)


class GPUPresentAcknowledgementCPU(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        out = os.environ.get('AGENT_OUT_DIR')
        if not out:
            raise RuntimeError('Run through scripts/agent-storage: AGENT_OUT_DIR required')
        cls.out = Path(out)
        source = (RUNTIME / 'runtime/src/gs/gpu/gpu.cpp').read_text()
        cls.scoped = presentation_scopes(source)
        cls.binary = cls.compile(cls.scoped, 'gpu-present-ack')

    @classmethod
    def compile(cls, source: str, name: str) -> Path:
        return compile_presentation_fixture(source, cls.out, name)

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
                if scenario != 'held-prequeue-short':
                    self.assertRegex(proc.stderr, r'after=2003 slot=6 result=finish-ready .*finish_us=\d+ finish_cpu_ticks=\d+')
                    self.assertRegex(proc.stderr, r'after=2003 slot=6 result=queue-submitted .*observed=[1-9]\d*')
                if scenario == 'held-prequeue-owner':
                    self.assertRegex(proc.stderr, r'after=2003 slot=6 result=queue-owner\b')

    def test_parallel_motion_leaves_room_for_mandatory_sources(self):
        for scenario, reason in (('held-producer-pressure','producer-pressure'),('held-native-pressure','native-pressure')):
            with self.subTest(scenario=scenario):
                with patch.dict(os.environ, {'AT1_MOTION_PRESENT_TRACE':'2001:2004'}):
                    os.environ.pop('AT1_MOTION_PARALLEL_FINISH_QA',None)
                    os.environ.pop('AT1_MOTION_RESERVE_HELD_QA',None)
                    proc = self.run_case(self.binary, 2, scenario)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('source priorities and both exact originals PASS', proc.stdout)
                self.assertIn(f'result={reason}', proc.stderr)

    def test_parallel_followup_preserves_intervening_source_runway(self):
        for scenario, receipt in (('held-source-pressure','declined warm follow-up'),('held-source-room','two interiors')):
            with self.subTest(scenario=scenario):
                with patch.dict(os.environ, {'AT1_MOTION_PRESENT_TRACE':'2001:2004','AT1_MOTION_PARALLEL_FINISH_QA':'1',
                                            'AT1_MOTION_RESERVE_HELD_QA':'0'}):
                    proc = self.run_case(self.binary, 2, scenario)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn(f'held source runway: {receipt} and exact B PASS', proc.stdout)
                if scenario == 'held-source-pressure':
                    self.assertRegex(proc.stderr, r'after=2003 slot=9 result=held-source-pressure .*runway_us=3666 ')
                else:
                    self.assertRegex(proc.stderr, r'after=2003 slot=6 result=queue-submitted ')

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
                if scenario=='reserve-h':
                    self.assertIn('result=held-slot-reserved',proc.stderr)
                    self.assertRegex(proc.stderr,r'after=2003 slot=6 result=selected .*runway_us=15900 ')
                    self.assertEqual(proc.stderr.count('[motion-output] hz=360'),1)
                    self.assertIn('[motion-output] held=2002 before=2001 after=2003 slot=6',proc.stderr)
                else:
                    self.assertNotIn('[motion-output] held=2002',proc.stderr)

    def test_default_held_parallel_stays_in_dx12_post_mode_two(self):
        for mode,backend,enabled in ((0,'dx12',False),(1,'dx12',False),(2,'dx12',True),(2,'vulkan',False)):
            with self.subTest(mode=mode,backend=backend):
                with patch.dict(os.environ, {}):
                    os.environ.pop('AT1_MOTION_PARALLEL_FINISH_QA',None)
                    os.environ.pop('AT1_MOTION_RESERVE_HELD_QA',None)
                    proc = self.run_case(self.binary, mode, 'default-held-parallel',backend,str(int(enabled)))
                self.assertEqual(proc.returncode,0,proc.stdout+proc.stderr)

    def test_motion_without_typed_author_keeps_fused_source(self):
        for scenario in ('motion-no-candidate', 'clocked-fused'):
            with self.subTest(scenario=scenario):
                proc = self.run_case(self.binary, 2, scenario)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('source operations: submits=1 acquired=1 presents=1 acks=1', proc.stdout)
                if scenario == 'clocked-fused':
                    self.assertIn('source lock: fused and retained exact deadline PASS', proc.stdout)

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

    def test_visible_unfused_sources_keep_idle_grace_and_retry_ownership(self):
        for mode, backend in RETAINED_VISIBILITY_ROUTES:
            with self.subTest(submit_thread=mode, backend=backend):
                proc = self.run_case(self.binary, mode, 'retained-visibility', backend)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('retained visibility: source, retry, redraw and idle grace PASS', proc.stdout)

    def test_field_history_requires_adjacent_actual_fields(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                proc = self.run_case(self.binary, mode, 'field-history')
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('field history: duplicate, skipped, rewind, progressive and reset PASS', proc.stdout)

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
                self.assertRegex(proc.stderr, r'\[motion-prepare\] before=101 after=102 slot=1 result=finish-expired\b')
                self.assertRegex(proc.stderr, r'\[motion-prepare\] before=109 after=110 slot=1 result=finish-ready\b')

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

    def test_lost_queued_frame_token_is_detected(self):
        capture = 'j.present_frame = view ? frame : 0;'
        self.assertEqual(self.scoped.count(capture), 1)
        mutant = self.compile(self.scoped.replace(capture, '(void)frame; j.present_frame = 0;', 1), 'gpu-present-lost-token')
        proc = self.run_case(mutant, 1)
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn('queued frame token', proc.stderr)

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

    def test_lost_queued_source_viewport_is_detected(self):
        capture = 'j.source_viewport_matches = !view || g_picture.source_viewport_matches;'
        self.assertEqual(self.scoped.count(capture), 1)
        mutant = self.compile(self.scoped.replace(capture, 'j.source_viewport_matches = true;', 1),
                              'gpu-present-lost-viewport')
        proc = self.run_case(mutant, 1)
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn('ack viewport mismatch', proc.stderr)

    def test_lost_window_layer_ticket_is_detected(self):
        capture='j.window_receipts = g_encoded_window_receipts;'
        self.assertEqual(self.scoped.count(capture),1)
        mutant=self.compile(self.scoped.replace(capture,'j.window_receipts={};',1),'gpu-present-lost-window-ticket')
        proc=self.run_case(mutant,1)
        self.assertEqual(proc.returncode,1,proc.stdout+proc.stderr)
        self.assertIn('window layer native acknowledgement',proc.stderr)

    def test_reintroduced_late_cap_veto_is_detected(self):
        present = 'status = wgpuSurfacePresent(g_surface);'
        self.assertEqual(self.scoped.count(present), 3)
        mutant = self.compile(self.scoped.replace(
            present, 'status = host_presentation::begin() ? wgpuSurfacePresent(g_surface) : WGPUStatus_Success;'),
            'gpu-present-late-cap')
        proc = self.run_case(mutant, 0)
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn('acquired image released without present/discard', proc.stderr)

    def test_bypassed_native_presentation_cap_is_detected(self):
        gate = 'if (!begin_source_surface(g_picture,original)) {'
        self.assertEqual(self.scoped.count(gate), 1)
        mutant = self.compile(self.scoped.replace(gate, 'if (false) {'), 'gpu-present-bypassed-cap')
        proc = self.run_case(mutant, 0)
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn('ack frame/status mismatch', proc.stderr)


if __name__ == '__main__':
    unittest.main()
