"""Production visual presentation with controlled source raster and native GPU APIs.

Publication, the submit worker, VisualSceneOutput, the clock, indexed completion,
surface recovery and the single display path retain production code. Full gpu.cpp
syntax is checked separately by test_shader_startup.py. No hardware FPS claim.
"""
from __future__ import annotations
from concurrent.futures import ThreadPoolExecutor

import os
from pathlib import Path
import re
import shlex
import subprocess
import unittest

PROJECT = Path(__file__).resolve().parents[3]
RUNTIME = Path(os.environ.get('AT1_RUNTIME_ROOT', PROJECT / 'upstream/runtime'))
VULKAN = Path(os.environ.get('AT1_VULKAN_ROOT', PROJECT / 'native/hal'))
VISUAL_RUNTIME_CASES = ('hz70', 'hz170', 'stall-pause', 'epoch-reset', 'resize', 'resources')
PRESENTATION_CASES = ('ack', 'acquire-retry', 'replace-unseen', 'surface-outdated', 'surface-lost', 'visual-ownership')
TERMINAL_CASES = ('lose-on-submit', 'lose-on-present', 'lose-on-acquire', 'lose-on-view',
                  'lose-on-oldest-fence', 'surface-error')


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
    original = scope(source, 'void submit() {')
    handover = original[original.index('    g_live_submissions.admit("resource"'):original.index('    post::go();')+len('    post::go();')]
    # Replace only the authored GPU raster, retaining production publication,
    # worker submission and presentation receipts.
    standin = '''void submit() {
    post::drain();
    const auto trace_frame=g_picture.frame;
    const bool card_work=false;
    const EncodeFrontierTrace *trace=nullptr;
    const auto enc=at1HalBeginEncoding(g_device);
    visual::publish();
    ''' + handover + '\n}'
    source = source.replace(original, standin, 1)
    for marker, body in (
        ('void flush_all() {', '{}'),
        ('bool seal_pc_scene(', '''{
            (void)src;(void)rect;(void)blit;(void)non_movie_source;
            (void)target_wide;(void)next_scene_aspect;
            fake::stage_scene(source_frame);
            g_picture.texture_scene=true;
            g_scene_texture.group=reinterpret_cast<At1HalDescriptorSet>(89);
            return true;
        }'''),
    ):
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
                PROJECT / 'native', VULKAN / 'include')]
    return [*cxx, *flags, *includes], link


def run_presentation_compile(command, *, timeout=180):
    proc = subprocess.run(command, capture_output=True, text=True, timeout=timeout)
    if proc.returncode:
        raise RuntimeError('CPU scope harness compilation failed:\n' + proc.stdout + proc.stderr)


def compile_presentation_support(out: Path):
    command, _ = presentation_compile_flags(out)
    sources = (RUNTIME / 'runtime/src/render/gpu/at1_hd_textures.cpp',
               RUNTIME / 'runtime/src/os.cpp', RUNTIME / 'engine/visual_scene.cpp')

    def compile_one(source):
        obj = out / (source.stem + '.o')
        run_presentation_compile([*command, '-c', str(source), '-o', str(obj)])
        return obj

    with ThreadPoolExecutor(max_workers=3) as pool:
        return list(pool.map(compile_one, sources))


def compile_presentation_fixture(source: str, out: Path, name: str, support=None) -> Path:
    out.mkdir(parents=True, exist_ok=True)
    if support is None:
        support = compile_presentation_support(out)
    generated = out / 'gpu_present_scopes.cpp'
    generated.write_text(source)
    binary = out / name
    command, link = presentation_compile_flags(out)
    run_presentation_compile([*command, str(PROJECT / 'tests/rendering/presentation/gpu_present_ack_cpu.cpp'),
                              *map(str, support), *link, '-o', str(binary)])
    return binary


def run_presentation_case(binary: Path, *args, visual_timing=False):
    env = os.environ.copy()
    for key in ('PS2_PRESENT_FAKE', 'PS2_PRESENT_LOG', 'PS2_HITCH_LOG',
                'AT1_VISUAL_TIMING'):
        env.pop(key, None)
    if visual_timing:
        env['AT1_VISUAL_TIMING'] = '1'
    try:
        return subprocess.run([str(binary), *args], env=env, capture_output=True, text=True, timeout=20)
    except subprocess.TimeoutExpired as exc:
        # TimeoutExpired carries bytes even with text=True. Report the failing
        # mode and the child output in the portable runner's JUnit diagnostics.
        output = b'\n'.join(part for part in (exc.stdout, exc.stderr) if part)
        details = output.decode(errors='replace')
        raise AssertionError(f'presentation case {args or ("default",)} timed out\n{details}') from None


class GPUPresentAcknowledgementCPU(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        out = os.environ.get('AGENT_OUT_DIR')
        if not out:
            raise RuntimeError('Run through scripts/agent-storage: AGENT_OUT_DIR required')
        source = (RUNTIME / 'runtime/src/render/gpu/gpu.cpp').read_text()
        cls.binary = compile_presentation_fixture(presentation_scopes(source),
                                                  Path(out) / 'gpu-present-ack', 'gpu-present-ack')

    def test_exact_receipts_and_recovery(self):
        for mode in ("native",):
            for case in PRESENTATION_CASES:
                with self.subTest(submit_thread=mode, case=case):
                    proc = run_presentation_case(self.binary, case)
                    self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                    self.assertIn(f'visual presentation {case}: PASS', proc.stdout)

    def test_terminal_failure_retires_the_exact_pending_source_once(self):
        for mode in ("native",):
            for case in TERMINAL_CASES:
                with self.subTest(submit_thread=mode, case=case):
                    proc = run_presentation_case(self.binary, case)
                    self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
                    self.assertEqual(re.findall(r'terminal source ACK (\d+) (\d+)', proc.stderr), [('99', '0')])
                    self.assertIn('terminal surface present failure' if case == 'surface-error'
                                  else 'terminal device loss', proc.stderr)

    def test_changed_content_includes_window_ui_and_overlay_without_source_receipts(self):
        for mode in ("native",):
            with self.subTest(submit_thread=mode):
                proc = run_presentation_case(self.binary, 'composite-content', visual_timing=True)
                self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
                keys = [int(value) for value in re.findall(r'\[visual-sample\].*? content=(\d+)', proc.stderr)]
                self.assertEqual(len(keys), 9, proc.stderr)
                self.assertNotEqual(keys[0], 0)
                self.assertEqual(keys[0], keys[1], 'a repeated world image changed the fingerprint')
                self.assertNotEqual(keys[1], keys[2], 'new window UI was invisible to telemetry')
                self.assertEqual(keys[2], keys[3], 'a new source receipt changed identical window content')
                self.assertNotEqual(keys[3], keys[4], 'updated window ink did not change content')
                self.assertNotEqual(keys[4], keys[5], 'visible overlay was absent from content')
                self.assertEqual(keys[5], keys[6], 'identical overlay upload changed content')
                self.assertEqual(keys[4], keys[7], 'hiding the overlay did not restore the visible content')
                self.assertEqual(keys[8], 0, 'known UI incorrectly certified unknown world content')


if __name__ == '__main__':
    unittest.main()
