"""Focused external-GS checks. No game, real PCSX2 device, HWND, or generated-game compilation.
Run through agent-storage; set WINDOWS_CXX to additionally exercise the native loader/transport.
"""
from __future__ import annotations
import json
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path('/home/xipong/agent-work-main')
PROJECT = Path(__file__).resolve().parents[1]
RUNTIME = Path(os.environ.get('PS2_RUNTIME_PORT', ROOT / 'builds/ArTonelicoNative/private/runtime-port'))
CXX = os.environ.get('CXX', str(ROOT / 'toolchains/clang-18.1.3/bin/clang++'))
WCXX = os.environ.get('WINDOWS_CXX', '')


def command(args, **kwargs):
    result = subprocess.run([str(a) for a in args], text=True, capture_output=True, timeout=150, **kwargs)
    if result.returncode:
        raise AssertionError(f'exit {result.returncode}: {args}\n{result.stdout}\n{result.stderr}')
    return result


def winpath(p):
    return command(['wslpath', '-w', str(Path(p).resolve())]).stdout.strip()


class ExternalGsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not os.environ.get('AGENT_OUT_DIR'):
            raise RuntimeError('use agent-storage run (isolated artifacts required)')
        cls.temp = tempfile.TemporaryDirectory(prefix='external-gs-', dir=os.environ['AGENT_OUT_DIR'])
        cls.out = Path(cls.temp.name)

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def test_native_gif_queue_privileges_fifo_and_baseline(self):
        exe = self.out / 'source-test'
        command([CXX, '-std=c++20', '-O1', '-g0', '-ffunction-sections', '-fdata-sections',
                 '-I' + str(RUNTIME / 'runtime/include'), '-I' + str(RUNTIME / 'runtime/src'),
                 PROJECT / 'tests/external_gs_source.cpp', RUNTIME / 'runtime/src/gs/gs.cpp',
                 RUNTIME / 'runtime/src/gs/gif.cpp', RUNTIME / 'runtime/src/gs/queue.cpp',
                 RUNTIME / 'runtime/src/at1_widescreen.cpp',
                 '-Wl,--gc-sections', '-pthread', '-o', exe])
        # Real widescreen session is linked; only unrelated host pointer receipt
        # remains inert in this no-window fixture. Preserve every GS/GIF assertion.
        for enabled in (False, True):
            with self.subTest(readback_profile=enabled):
                env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
                if enabled:
                    env['PS2_READBACK_PROFILE'] = '77:77'
                result = command([exe], env=env)
                self.assertIn('contracts PASS', result.stdout)
                if enabled:
                    self.assertIn('ee_external=2/2/1/1', result.stderr)
                    self.assertIn('render_external=2/2/1/1', result.stderr)

    def test_imported_game_archive_cmake(self):
        # Only configure/generate a tiny sentinel, never compile the generated game.
        generated = self.out / 'generated'
        generated.mkdir(exist_ok=True)
        unit = generated / 'sentinel.cpp'
        unit.write_text('#error this generated unit must not compile in imported mode\n', encoding='utf-8')
        archive = self.out / 'game.a'
        archive.write_bytes(b'!<arch>\n')
        runtime_archive = self.out / 'runtime.a'
        runtime_archive.write_bytes(b'!<arch>\n')
        for imported in (True, False):
            with self.subTest(imported=imported):
                build = self.out / ('imported' if imported else 'generated-default')
                command(['cmake', '-S', RUNTIME, '-B', build, '-G', 'Unix Makefiles',
                         '-DCMAKE_CXX_COMPILER=' + CXX, '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',
                         '-DPS2_RUNTIME_LIB=' + str(runtime_archive), '-DPS2_GENERATED=' + str(generated),
                         '-DPS2_GAME_LIB=' + (str(archive) if imported else '')])
                records = json.loads((build / 'compile_commands.json').read_text())
                self.assertEqual(any(Path(row['file']) == unit for row in records), not imported)
                if imported:
                    ninja = (build / 'CMakeFiles/ps2run.dir/link.txt').read_text()
                    self.assertIn(str(archive), ninja)
                    self.assertIn(str(runtime_archive), ninja)  # interface dependency retained

    def apply_stack(self, patches, directory):
        old_files = {line[6:] for patch in patches for line in patch.read_text().splitlines()
                     if line.startswith('--- a/')}
        overlay = self.out / directory
        overlay.mkdir()
        for name in old_files:
            data = command(['git', '-C', RUNTIME, 'show', 'HEAD:' + name]).stdout
            target = overlay / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(data, encoding='utf-8')
        for patch in patches:
            command(['git', 'apply', '--check', patch], cwd=overlay)
            command(['git', 'apply', patch], cwd=overlay)
        return overlay

    def test_incremental_patch_applies_over_reviewed_video_and_ipu(self):
        patches = [PROJECT / 'patches' / name for name in
                   ('native-resolution.patch', 'native-ipu-decode.patch', 'native-external-gs.patch')]
        overlay = self.apply_stack(patches, 'patch-overlay')
        binding = json.loads((PROJECT / 'config/runtime-external-gs-binding.json').read_text())
        external_files = {line[6:] for line in patches[-1].read_text().splitlines() if line.startswith('+++ b/')}
        for name in external_files:
            # The historical GS-only stack remains reproducible after the live
            # private worktree acquires text integration in its shared files.
            self.assertEqual(hashlib.sha256((overlay / name).read_bytes()).hexdigest(), binding['files'][name], name)
        fixer = ROOT / 'toolchains/ps2-gs-fixer'
        command(['git', '-C', fixer, 'apply', '--check', PROJECT / 'patches/external-gs-fixer-extension.patch'])

    def test_current_text_stack_matches_bound_runtime_and_canonical_sources(self):
        binding = json.loads((PROJECT / 'config/runtime-text-binding.json').read_text())
        patches = [PROJECT / entry['path'] for entry in binding['patches']]
        overlay = self.apply_stack(patches, 'text-patch-overlay')
        for name, expected in binding['files'].items():
            self.assertEqual(hashlib.sha256((overlay / name).read_bytes()).hexdigest(), expected, name)
            self.assertEqual((overlay / name).read_bytes(), (RUNTIME / name).read_bytes(), name)
        for stem in ['at1_text_overlay', 'at1_text_bootstrap']:
            for suffix, folder in [('.hpp', 'include'), ('.cpp', 'src')]:
                self.assertEqual((PROJECT / 'native' / (stem + suffix)).read_bytes(),
                                 (RUNTIME / 'runtime' / folder / (stem + suffix)).read_bytes())

    def test_savestate_refused_before_machine_mutation(self):
        # This safety boundary must stay at the public machine owner, not only late in GS serialization.
        text = (RUNTIME / 'runtime/src/system.cpp').read_text()
        machine = text.split('void machine_state(state::Stream &s) {', 1)[1]
        self.assertLess(machine.index('gs::external::selected()'), machine.index('s.bytes(magic'))
        self.assertIn('cold boot only; memory cards unchanged', machine)
        win = (RUNTIME / 'host/window.cpp').read_text()
        self.assertIn('if (external) ps2::drain_vu_thread()', win)
        self.assertIn('if (!gs::external::selected() && gs::queue::vu().empty()) return;', text)
        fence = text.split('case gs::queue::kVuFence:', 1)[1]
        self.assertLess(fence.index('out.flush()'), fence.index('g_vu_fence.fetch_add(1)'))
        self.assertLess(win.index('ps2::shutdown_graphics(); // GSclose'), win.index('if (g_card.state.load() == 0) SDL_Quit()'))

    @unittest.skipUnless(WCXX, 'WINDOWS_CXX not set; Windows native compiler optional')
    def test_windows_header_syntax(self):
        deps = ROOT / 'toolchains/ps2-native-deps/windows-x64'
        includes = [RUNTIME / 'runtime/include', RUNTIME / 'runtime/src',
                    deps / 'sdl2/include/SDL2', deps / 'wgpu-native/include']
        for f in ['runtime/src/gs/external.cpp', 'runtime/src/gs/gs.cpp', 'runtime/src/gs/gif.cpp',
                  'runtime/src/system.cpp', 'host/window.cpp']:
            with self.subTest(file=f):
                command([WCXX, '-std=c++20', '-msse4.1', '-fsyntax-only', '-ferror-limit=3', '-DPS2_GPU',
                         *['-I' + winpath(i) for i in includes], winpath(RUNTIME / f)], env=self.windows_env())

    def windows_env(self, extra=None):
        env = {k: v for k, v in os.environ.items() if not k.startswith(('PS2_', 'FIXTURE_'))}
        env['TEMP'] = env['TMP'] = winpath(self.out)
        env.update(extra or {})
        keys = ['TEMP', 'TMP', *(extra or {}).keys()]
        env['WSLENV'] = ':'.join(filter(None, [env.get('WSLENV', ''), *keys]))
        return env

    @unittest.skipUnless(WCXX, 'WINDOWS_CXX not set; Windows synthetic transport optional')
    def test_windows_production_loader_transport_and_refusals(self):
        fixture = self.out / 'GS путь 空間'
        (fixture / 'resources/shaders').mkdir(parents=True)
        (fixture / 'textures/replacements').mkdir(parents=True)
        exe = fixture / 'transport.exe'
        inc = ['-I' + winpath(RUNTIME / 'runtime/include'), '-I' + winpath(RUNTIME / 'runtime/src/gs')]
        command([WCXX, '-std=c++20', '-O1', '-static', *inc,
                 winpath(PROJECT / 'tests/external_gs_transport.cpp'), winpath(RUNTIME / 'runtime/src/gs/external.cpp'),
                 '-o', winpath(exe)], env=self.windows_env())
        exe.chmod(0o755)  # native compiler does not set the WSL executable bit
        dlls = {}
        for name, define in [('ok', ''), ('missing-reset', '-DOMIT_SOFT_RESET'), ('bad-api', '-DBAD_VERSION')]:
            dll = fixture / (name + '.dll')
            command([WCXX, '-std=c++20', '-O1', '-shared', '-static', *inc, *([define] if define else []),
                     winpath(PROJECT / 'tests/external_gs_fake_dll.cpp'), '-o', winpath(dll)], env=self.windows_env())
            dlls[name] = dll
        base = {'PS2_GS_BACKEND': 'pcsx2', 'PS2_PCSX2_GS_DLL': winpath(dlls['ok']),
                'PS2_PCSX2_GS_RESOURCES': winpath(fixture / 'resources'),
                'PS2_PCSX2_GS_CACHE': winpath(fixture / 'cache'),
                'PS2_PCSX2_GS_TEXTURES': winpath(fixture / 'textures/replacements')}
        for mode in ('ok', 'wide'):
            with self.subTest(mode=mode):
                self.assertIn('transport PASS', command([exe, mode], env=self.windows_env(base)).stdout)
        self.assertIn('selection PASS', command([exe, 'off'], env=self.windows_env()).stdout)
        cases = [('headless', {}, 'requires an attached Win32 HWND'),
                 ('owner', {}, 'outside its window/render owner'),
                 ('ok', {'PS2_GS_BACKEND': 'unknown'}, 'must be empty or pcsx2'),
                 ('ok', {'PS2_PCSX2_GS_DLL': winpath(dlls['missing-reset'])}, 'pcsx2gs_gif_soft_reset'),
                 ('ok', {'PS2_PCSX2_GS_DLL': winpath(dlls['bad-api'])}, 'C ABI v4'),
                 ('ok', {'PS2_PCSX2_GS_DLL': 'relative.dll'}, 'explicit absolute Windows path'),
                 ('ok', {'PS2_PCSX2_GS_RESOURCES': ''}, 'explicit absolute Windows path'),
                 ('ok', {'PS2_PCSX2_GS_CACHE': winpath(dlls['ok'])}, 'cannot create explicit'),
                 ('ok', {'PS2_PCSX2_GS_TEXTURES': winpath(fixture) + ';texture_precache=1'}, 'without option delimiters'),
                 ('ok', {'PS2_SDL_RENDERER': '1'}, 'conflicts')]
        for mode, changes, expected in cases:
            with self.subTest(mode=mode, changes=changes):
                result = subprocess.run([str(exe), mode], text=True, capture_output=True, timeout=30,
                                        env=self.windows_env(base | changes))
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(expected, result.stderr)
                self.assertIn('no backend fallback', result.stderr)


if __name__ == '__main__':
    unittest.main(verbosity=2)
