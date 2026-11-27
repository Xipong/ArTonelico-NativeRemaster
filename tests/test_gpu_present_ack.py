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

PROJECT = Path(__file__).resolve().parents[1]
RUNTIME = Path(os.environ.get('AT1_RUNTIME_ROOT', PROJECT / 'upstream/runtime'))
WGPU = Path(os.environ.get('AT1_WGPU_ROOT', PROJECT / 'tests/vendor/wgpu-native'))


def scope(source: str, marker: str) -> str:
    start = source.index(marker)
    opening = source.index('{', start)
    # Ignore comments and literals while balancing the C++ scope. Preserve offsets.
    masked = re.sub(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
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
    const struct { bool deferred_upload; } chunk_state{post_writes};
    const bool post_blit = post::g_blit_pending && post_writes && present_view;
    // Controlled raster boundary; real immutable picture selection and receipt
    // handover/completion remain below. No test treats submit as presentation.
    if (std::exchange(motion::request,0)) motion::clear(); // no complete recipe for this fixture
    const std::uint64_t resident_skipped = 0; // no resident texture work encoded
    const std::uint64_t hse_submission = 0; // no raster owner in this stand-in
    const std::uint64_t motion_seal = 0; // no ordered native seal in this stand-in
    const std::uint64_t trace_frame = 0;
    WGPUCommandEncoder enc = reinterpret_cast<WGPUCommandEncoder>(11);
    g_encoded_window_receipts={};
    if(present_view) encode_picture(enc, present_view);
    ''' + handover + ''' else {
        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
        g_live_submissions.submit(cmd);
        wgpuCommandBufferRelease(cmd);
        wgpuCommandEncoderRelease(enc);
        g_live_submissions.poll();
    }
}'''
    source = source.replace(submit, standin, 1)
    source = source.replace(scope(source, 'void hse_submitted('),
                            'void hse_submitted(std::uint64_t serial) { if(serial) std::abort(); }', 1)
    # This CPU fixture has no native geometry or real WGPU resources. Keep the
    # delayed-original and actual surface ownership code, replacing only
    # the GPU recipe publisher. The real renderer is covered offscreen.
    production_motion = scope(source, 'namespace motion {')
    publisher = scope(production_motion, 'void publish() try {')
    recovery = scope(production_motion, 'catch (const std::bad_alloc &) {')
    motion_standin = production_motion.replace('std::unique_ptr<SceneMotionOutput> output;', 'SceneMotionOutput *output{};')
    motion_standin = motion_standin.replace(publisher + ' ' + recovery, 'void publish() {}')
    motion_standin = motion_standin.replace('    if (output) output->reset();\n', '')
    source = source.replace(production_motion, motion_standin, 1)
    for marker, body in [
        ('void drain() {', '{ ++fake::drain_calls; ' + scope(source, 'void drain() {').split('{', 1)[1]),
        ('void flush_all() {', '{}'),
        ('void encode_picture(WGPUCommandEncoder enc, WGPUTextureView present_view,', '''{
            (void)enc; (void)present_view; (void)retained_group; (void)words;
            g_encoded_window_receipts={};
            if(!scene_only && fake::window_layer_encoded) {
                const auto layers=g_window_pictures.shown(at1::window_ui::display());
                for(unsigned i=0;i<layers.size();++i)if(layers[i])
                    g_encoded_window_receipts[i]={layers[i]->packet.frame,layers[i]->packet.space.display.revision,layers[i]->packet.owner_epoch,layers[i]->packet.layer};
            }
        }'''),
        ('bool seal_pc_scene(', '''{
            (void)src; (void)rect; (void)blit; (void)source_frame; (void)non_movie_source; (void)target_wide; (void)classic_stamp; (void)next_scene_aspect;
            // Scene resources are consumed only by the recording bodies omitted here.
            (void)g_scene_group; (void)g_scene_pixels; (void)g_scene_capacity;
            if (fake::native_texture_without_motion) {
                g_picture.texture_scene=true; // exact texture seal, no candidate token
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
        generated = cls.out / 'gpu_present_scopes.cpp'
        generated.write_text(source)
        binary = cls.out / name
        flags = ['-std=c++20', '-O1', '-g', '-ffp-contract=off', '-DPS2_GPU',
                 '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                 '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
                 '-Wno-missing-field-initializers', '-pthread']
        if os.environ.get('AT1_GPU_ACK_SANITIZE') == '1':
            flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
        cmd = [*shlex.split(os.environ.get('CXX', 'clang++')), *flags,
               '-I' + str(cls.out), '-I' + str(RUNTIME / 'runtime/src/gs/gpu'),
               '-I' + str(RUNTIME / 'runtime/src'), '-I' + str(RUNTIME / 'runtime/include'),
               '-I' + str(RUNTIME / 'engine/include'), '-I' + str(PROJECT / 'native'),
               '-I' + str(WGPU / 'include'), str(PROJECT / 'tests/gpu_present_ack_cpu.cpp'),
               str(RUNTIME / 'runtime/src/gs/gpu/at1_hd_textures.cpp'),
               '-o', str(binary)]
        proc = subprocess.run(cmd, capture_output=True, text=True, timeout=180)
        if proc.returncode:
            raise RuntimeError('CPU scope harness compilation failed:\n' + proc.stdout + proc.stderr)
        return binary

    def run_case(self, binary, mode, *args):
        env = os.environ.copy()
        for key in ('PS2_PRESENT_FAKE', 'PS2_PRESENT_LOG', 'PS2_HITCH_LOG', 'AT1_FUSE_DX12_SOURCE'):
            env.pop(key, None)
        env['PS2_GPU_SUBMIT_THREAD'] = str(mode)
        return subprocess.run([str(binary), *args], env=env, capture_output=True, text=True, timeout=20)

    def test_sync_and_both_async_write_modes(self):
        for mode in (0, 1, 2):
            with self.subTest(submit_thread=mode):
                proc = self.run_case(self.binary, mode)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                self.assertIn('GPU presentation acknowledgement CPU: PASS', proc.stdout)
                print(proc.stdout.strip())

    def test_motion_without_typed_author_keeps_fused_source(self):
        proc = self.run_case(self.binary, 2, 'motion-no-candidate')
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn('source operations: submits=1 acquired=1 presents=1 acks=1', proc.stdout)

    def test_returned_device_loss_retires_exact_source_negatively(self):
        for mode in (0, 1, 2):
            for where in ('lose-on-submit', 'lose-on-present', 'lose-on-acquire', 'lose-on-retained-acquire',
                          'lose-on-view', 'lose-on-retained-view'):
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
        gate = 'if (!host_presentation::begin()) {'
        self.assertEqual(self.scoped.count(gate), 1)
        mutant = self.compile(self.scoped.replace(gate, 'if (false) {'), 'gpu-present-bypassed-cap')
        proc = self.run_case(mutant, 0)
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn('ack frame/status mismatch', proc.stderr)


if __name__ == '__main__':
    unittest.main()
