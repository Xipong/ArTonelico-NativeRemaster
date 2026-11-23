"""Real Windows launcher tests; synthetic in-process callback only, no game, HWND or file picker.

agent-storage run --task at-launcher-tests --keep out/launcher-tests.json -- \
  agent-python -B tests/test_port_launcher.py [--player <private EXE>] [--real-game-data <own component directory>]
The test-only build pins a generated ELF hash at compile time. Production has no
runtime source-check override and must reject the same synthetic boot.elf.
Run the full suite from WSL Python (Windows child processes, POSIX fixture links).
Use --case for an exact case without disabling any assertions in it.
"""
from __future__ import annotations
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest

PROJECT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('windows_toolchain', PROJECT / 'tools/windows_toolchain.py')
builder = importlib.util.module_from_spec(spec)
spec.loader.exec_module(builder)
ELF = bytearray(b'\0' * 512)
ELF[:7] = b'\x7fELF\x01\x01\x01'
struct.pack_into('<HH', ELF, 16, 2, 8)
ELF[52:] = bytes((i * 17 + 5) % 256 for i in range(len(ELF) - 52))
SYNTHETIC_HASH = hashlib.sha256(ELF).hexdigest()
OPTIONS = None
RESULTS = []


LAYOUT = b'AT1LAY01\nsynthetic index; not admitted by the game runtime\n'


def make_bundle(path):
    path.mkdir()
    (path / 'boot.elf').write_bytes(ELF)
    (path / 'disc.at1layout').write_bytes(LAYOUT)
    return path


def run(args, *, env=None, cwd=None):
    result = subprocess.run([str(a) for a in args], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            text=True, encoding='utf-8', errors='replace', env=env, cwd=cwd,
                            timeout=180 if 'clang++' in str(args[0]) else 50)
    return result


def native_json(exe, *args, env=None, cwd=None):
    result = run([exe, '--non-interactive', *args], env=env, cwd=cwd)
    try:
        payload = json.loads(result.stdout)
    except ValueError:
        raise AssertionError(f'no JSON from {exe}, exit={result.returncode}: {result.stdout!r} {result.stderr!r}')
    return result, payload


SOURCE_BINDINGS = ('native/port_launcher.cpp', 'native/at1_player_settings.hpp',
                   'upstream/runtime/host/presentation.hpp',
                   'native/at1_font_profiles.hpp', 'assets/fonts/profiles.json',
                   'native/at1_battle_text.hpp', 'native/at1_named_text.hpp',
                   'native/at1_utf8.hpp', 'config/launcher-defaults.ini')
LIBRARIES = ('-lbcrypt', '-lshell32', '-luser32')
EXPECTED_ELF = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
CALLBACK_SOURCE = r"""
#define AT1_EMBEDDED_PLAYER
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <memory>
// Retain the real error and exit code, but never open a startup dialog in
// this callback-only fixture, even when testing the argv[0]-only path.
static int WINAPI fixture_message_box(HWND, LPCWSTR, LPCWSTR, UINT) { return IDCANCEL; }
#define MessageBoxW fixture_message_box
#include "@LAUNCHER_SOURCE@"
#undef MessageBoxW
port::W env_value(const wchar_t *name) {
    DWORD n = GetEnvironmentVariableW(name, nullptr, 0);
    if (!n) return L"";
    port::W value(n, L'\0'); GetEnvironmentVariableW(name, value.data(), n); value.resize(n - 1); return value;
}
int observe_game(int argc, char **argv) {
    std::vector<port::W> args;
    for (int i = 0; i < argc; ++i) args.push_back(port::wide(argv[i]));
    port::W cwd(32768, L'\0'); DWORD n = GetCurrentDirectoryW(DWORD(cwd.size()), cwd.data()); cwd.resize(n);
    std::string out = "{\"cwd\":" + port::json(cwd) +
        ",\"interpolation_hz\":" + std::to_string(host_presentation::interpolation_hz()) + ",\"argv\":[";
    bool first = true;
    for (auto &arg : args) { if (!first) out += ','; first = false; out += port::json(arg); }
    out += "],\"environment\":{"; first = true;
    for (auto key : {L"PS2_GS", L"PS2_GPU_BACKEND", L"PS2_NATIVE_SNAPSHOT", L"PS2_NATIVE_TEXTURES", L"PS2_AT1_TEXTURE_LOCALE_ROOT", L"PS2_GS_BACKEND", L"PS2_PCSX2_GS_DLL", L"PS2_PCSX2_GS_RESOURCES", L"PS2_PCSX2_GS_CACHE",
                    L"PS2_PCSX2_GS_TEXTURES", L"PS2_EE_LIVE", L"PS2_VU_LIVE", L"PS2_WINDOW_WIDTH", L"PS2_WINDOW_HEIGHT",
                    L"PS2_FULLSCREEN", L"PS2_SCALE", L"PS2_RENDER_PERCENT", L"PS2_WINDOW_TITLE", L"PS2_PCSX2_GS_SNAPSHOT",
                    L"PS2_PLAYER_SETTINGS", L"PS2_PLAYER_MENU", L"PS2_PRESENT_FPS", L"PS2_GPU_MIDPOINT_PRESENT", L"PS2_CURSOR_SCALE", L"PS2_NO_LIMIT", L"PS2_PC_DEFAULT_CARD", L"PS2_VU_CXX", L"PS2_PAD_SCRIPT", L"DOD_TEST", L"SDL_AUDIODRIVER", L"SDL_VIDEODRIVER", L"AT1_LOSSLESS_MUSIC",
                    L"PS2_AT1_TEXT_PACKAGE", L"PS2_AT1_TEXT_SOURCE", L"PS2_AT1_TEXT_MODE", L"PS2_AT1_TEXT_FONT_PROFILE",
                    L"PS2_AT1_TEXT_FONT", L"PS2_AT1_TEXT_PROPORTIONAL", L"PS2_AT1_UI_PACKAGE", L"PS2_AT1_NATIVE_LABELS",
                    L"PS2_AT1_NATIVE_BATTLE_NAMES", L"PS2_AT1_NATIVE_BATTLE_COMMANDS",
                    L"TEMP", L"TMP", L"SteamAppId", L"SDL_GAMECONTROLLERCONFIG"}) {
        if (!first) out += ','; first = false; out += port::json(port::W(key)) + ':' + port::json(env_value(key));
    }
    port::output(out + "}}\n");
    auto marker = port::join(cwd, L"callback-marker.txt");
    port::Handle f(CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    return f.h == INVALID_HANDLE_VALUE ? 41 : 37;
}

int main() {
    int argc = 0; auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<port::W> args(argv, argv + argc); LocalFree(argv);
    if (args.size() == 3 && (args[1] == L"--atomic-save" || args[1] == L"--atomic-save-locked")) {
        try {
            std::unique_ptr<port::Reader> lock;
            if (args[1] == L"--atomic-save-locked") lock = std::make_unique<port::Reader>(args[2]);
            at1_player_settings::atomic_ini(port::fs::path(args[2]), {{"fps_limit", "144"}, {"cursor_scale", "150"}});
            port::output("{\"ok\":true}\n"); return 0;
        } catch (const std::exception &e) { port::output("{\"ok\":false,\"error\":" + port::json(std::string(e.what())) + "}\n"); return 2; }
    }
    if (args.size() == 2 && args[1] == L"--test-desktop-mode") {
        DEVMODEW mode{}; mode.dmSize = sizeof(mode);
        if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode)) return 1;
        port::output(std::to_string(mode.dmPelsWidth) + " " + std::to_string(mode.dmPelsHeight)); return 0;
    }
    if (args.size() == 2 && args[1] == L"--quote-self-test") {
        std::vector<port::W> cases{L"sentinel.exe", L"", L"C:\\hello world\\", L"quote\"and\\\\tail\\", L"Юникод 空", L"a\\\\\"b"};
        port::W cmd;
        for (auto &s : cases) { if (!cmd.empty()) cmd += L' '; cmd += port::quote(s); }
        int count = 0; auto parsed = CommandLineToArgvW(cmd.c_str(), &count);
        bool ok = parsed && count == int(cases.size());
        for (int i = 0; ok && i < count; ++i) ok = parsed[i] == cases[i];
        LocalFree(parsed); port::output(ok ? "quoting PASS\n" : "quoting FAIL\n"); return ok ? 0 : 9;
    }
    return port::embedded_start(observe_game, nullptr);
}
"""


class LauncherTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        global OPTIONS
        if OPTIONS is None:
            OPTIONS = SimpleNamespace(player=None, cxx=builder.DEFAULT_CXX, real_game_data=None)
        if not Path(OPTIONS.cxx).is_file() or (os.name != 'nt' and not shutil.which('wslpath')):
            raise unittest.SkipTest('requires an existing Windows compiler and native Windows/WSL execution')
        if not os.environ.get('AGENT_OUT_DIR'):
            raise RuntimeError('use agent-storage run')
        cls.source_hashes = {name: builder.digest(PROJECT / name) for name in SOURCE_BINDINGS}
        cls.temp = tempfile.TemporaryDirectory(prefix='embedded-player-', dir=os.environ['AGENT_OUT_DIR'])
        cls.root = Path(cls.temp.name)
        cls.production = cls.root / 'production-player.exe'
        cls.fixture = cls.root / 'portable путь 空間'
        (cls.fixture / 'config').mkdir(parents=True)
        shutil.copy2(PROJECT / 'config/launcher-defaults.ini', cls.fixture / 'config/launcher-defaults.ini')
        for font in ['mplusrounded1c/MPLUSRounded1c-Medium.ttf', 'ptserifcaption/PT_Serif-Caption-Web-Regular.ttf']:
            target = cls.fixture / 'assets/fonts' / font
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(b'synthetic font; callback does not rasterize glyphs')
        shutil.copy2(PROJECT / 'assets/fonts/profiles.json', cls.fixture / 'assets/fonts/profiles.json')
        cls.text_package = cls.fixture / 'optional пакет.at1ru'
        cls.text_package.write_bytes(b'synthetic package; embedded callback observes environment only')
        cls.ru_story = cls.fixture / 'localization/ru-opening/opening.at1ru'
        cls.ru_ui = cls.fixture / 'localization/ru-opening/basic-ui.at1ui'
        cls.ru_story.parent.mkdir(parents=True)
        for target in [cls.ru_story, cls.ru_ui]:
            target.write_bytes(b'synthetic package; embedded callback observes environment only')
        cls.ui_package = cls.fixture / 'optional UI пакет.at1ui'
        cls.ui_package.write_bytes(b'synthetic UI package; embedded callback observes environment only')
        cls.bundle = make_bundle(cls.fixture / 'game-data')
        cls.exe = cls.fixture / 'ArTonelico.exe'
        cls.winenv = builder.windows_env(cls.root)
        cls.winenv.setdefault('WSLENV', '')
        source = cls.root / 'embedded_callback.cpp'
        include = builder.winpath(PROJECT / 'native/port_launcher.cpp').replace('\\', '/')
        source.write_text(CALLBACK_SOURCE.replace('@LAUNCHER_SOURCE@', include), encoding='utf-8')
        def compile_fixture(target, synthetic):
            flags = ['-DARTONELICO_TEST_SOURCE_SHA256="' + SYNTHETIC_HASH + '"'] if synthetic else []
            result = run([str(OPTIONS.cxx), *builder.FLAGS, *flags,
                          builder.winpath(source), *LIBRARIES, '-o', builder.winpath(target)], env=cls.winenv)
            if result.returncode:
                raise AssertionError(result.stdout + result.stderr)
            target.chmod(0o755)
        compile_fixture(cls.exe, True)
        if getattr(OPTIONS, 'player', None) is not None:
            shutil.copy2(OPTIONS.player.resolve(strict=True), cls.production)
            cls.production.chmod(0o755)
        else:
            compile_fixture(cls.production, False)
        if cls.source_hashes != {name: builder.digest(PROJECT / name) for name in SOURCE_BINDINGS}:
            raise AssertionError('player sources changed during fixture compilation')

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def tearDown(self):
        RESULTS.append(self.id())

    def call(self, *args, production=False, env=None):
        return native_json(self.production if production else self.exe, *args,
                           env=env or self.winenv, cwd=self.root)

    def test_steam_deck_default_and_explicit_override(self):
        env = self.winenv.copy()
        env['WSLENV'] += ':SteamDeck'
        monitor = run([self.exe, '--test-desktop-mode'], env=env)
        self.assertEqual(monitor.returncode, 0)
        w, h = monitor.stdout.strip().split()
        for marker, args, expected in [('1', [], ('1280', '800', '1')),
                                       ('0', [], (w, h, '1')),
                                       ('0', ['--fullscreen', '0'], (w, h, '0')),
                                       ('11', [], (w, h, '1')),
                                       ('1', ['--profile', 'desktop-qhd'], ('2560', '1440', '0'))]:
            env['SteamDeck'] = marker
            r, payload = self.call('--dry-run', *args, env=env)
            self.assertEqual(r.returncode, 0, payload)
            self.assertEqual(tuple(payload['environment'][k] for k in
                                   ('PS2_WINDOW_WIDTH', 'PS2_WINDOW_HEIGHT', 'PS2_FULLSCREEN')), expected)

    def test_ordinary_no_argument_entry_launches_game_without_legacy_overlay(self):
        # Entire root is synthetic and private; no game or HWND can be created.
        root = self.root / 'ordinary-player'
        root.mkdir()
        exe = root / 'ArTonelico.exe'; shutil.copy2(self.exe, exe); exe.chmod(0o755)
        make_bundle(root / 'game-data')
        env = self.winenv.copy()
        env['PS2_PLAYER_MENU'] = '1'
        env['PS2_PLAYER_SETTINGS'] = 'inherited-unowned-settings.ini'
        env['WSLENV'] += ':PS2_PLAYER_MENU:PS2_PLAYER_SETTINGS'
        result = run([exe], env=env)
        payload = json.loads(result.stdout)
        self.assertEqual(result.returncode, 37, payload)
        data = root / 'user-data'
        observed = json.loads((data / 'logs' / Path(payload['log'].replace('\\', '/')).name).read_text(encoding='utf-8'))['environment']
        self.assertEqual(observed['PS2_PLAYER_SETTINGS'], builder.winpath(data / 'player-settings.ini'))
        self.assertEqual(observed['PS2_PLAYER_MENU'], '0')
        self.assertEqual(observed['PS2_RENDER_PERCENT'], '100')
        self.assertEqual(observed['PS2_SCALE'], '')
        self.assertFalse((data / 'player-settings.ini').exists())  # launch itself does not rewrite preferences
        diagnostic, plan = native_json(exe, '--dry-run', '--frames', '1', env=env)
        self.assertEqual(diagnostic.returncode, 0, plan)
        self.assertEqual(plan['environment']['PS2_PLAYER_MENU'], '0')

    def test_saved_interpolation_is_a_host_request_not_an_environment_mode(self):
        data = self.root / 'motion-settings'
        data.mkdir()
        data_arg = ('--user-data', builder.winpath(data))
        ini = data / 'player-settings.ini'
        env = self.winenv.copy()
        env['PS2_GPU_MIDPOINT_PRESENT'] = '1'  # inherited QA flag is stripped
        env['WSLENV'] += ':PS2_GPU_MIDPOINT_PRESENT'
        r, plan = self.call('--dry-run', *data_arg, env=env)
        self.assertEqual(r.returncode, 0, plan)
        self.assertEqual(plan['interpolation_hz'], 0)
        bad = '[launcher]\ninterpolation_hz=60\n'
        ini.write_text(bad, encoding='utf-8')
        r, plan = self.call('--dry-run', *data_arg, env=env)
        self.assertEqual(r.returncode, 2, plan)
        self.assertIn('interpolation_hz', plan['error'])
        self.assertEqual(ini.read_text(encoding='utf-8'), bad)
        good = '[launcher]\ninterpolation_hz=240\nfps_limit=60\n'
        ini.write_text(good, encoding='utf-8')
        r, plan = self.call('--dry-run', *data_arg, env=env)
        self.assertEqual(r.returncode, 0, plan)
        self.assertEqual(plan['interpolation_hz'], 240)
        self.assertEqual(plan['environment']['PS2_PRESENT_FPS'], '60')
        self.assertNotIn('PS2_GPU_MIDPOINT_PRESENT', plan['environment'])
        self.assertEqual(list(data.iterdir()), [ini])
        r, payload = self.call(*data_arg, env=env)
        self.assertEqual(r.returncode, 37, payload)
        log = data / 'logs' / Path(payload['log'].replace('\\', '/')).name
        observation = json.loads(log.read_text(encoding='utf-8'))
        self.assertEqual(observation['interpolation_hz'], 240)
        self.assertEqual(observation['environment']['PS2_PRESENT_FPS'], '60')
        self.assertEqual(observation['environment']['PS2_GPU_MIDPOINT_PRESENT'], '')
        self.assertEqual(ini.read_text(encoding='utf-8'), good)

    def test_ordinary_and_diagnostic_plans_disable_legacy_overlay_explicitly(self):
        data = self.root / 'overlay-free plans'; data.mkdir()
        env = self.winenv.copy()
        env['PS2_PLAYER_MENU'] = '1'
        env['WSLENV'] += ':PS2_PLAYER_MENU'
        for extension in ['.ppm']:
            for diagnostics in [[], ['--frames', '1'], ['--press', '0:start'],
                                ['--snapshot', builder.winpath(data / ('closing' + extension))]]:
                with self.subTest(diagnostics=diagnostics):
                    result, payload = self.call('--dry-run',
                                                '--user-data', builder.winpath(data), *diagnostics, env=env)
                    self.assertEqual(result.returncode, 0, payload)
                    self.assertFalse(payload['launched'])
                    self.assertEqual(payload['environment']['PS2_PLAYER_MENU'], '0')
                    self.assertEqual(payload['environment']['PS2_PLAYER_SETTINGS'], builder.winpath(data / 'player-settings.ini'))
                    self.assertEqual(list(data.iterdir()), [])
        self.assertFalse((self.fixture / 'user-data').exists())

    def test_atomic_player_settings_commit_failure_and_reparse(self):
        data = self.root / 'atomic-player'; data.mkdir()
        target = data / 'player-settings.ini'
        def save(mode='--atomic-save'):
            result = run([self.exe, mode, builder.winpath(target.parent) + '\\' + target.name], env=self.winenv)
            return result, json.loads(result.stdout)
        result, payload = save()
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(target.read_text(encoding='utf-8'), '[launcher]\ncursor_scale=150\nfps_limit=144\n')
        target.write_bytes(b'[launcher]\nfps_limit=60\n')
        before = target.read_bytes()
        result, payload = save('--atomic-save-locked')
        self.assertEqual(result.returncode, 2, payload)
        self.assertIn('cannot commit', payload['error'])
        self.assertEqual(target.read_bytes(), before)
        self.assertEqual(list(data.iterdir()), [target])
        saved = self.root / 'unowned-atomic.ini'; target.rename(saved)
        os.symlink(saved, target)
        try:
            result, payload = save()
            self.assertEqual(result.returncode, 2, payload)
            self.assertIn('symlinks/junctions', payload['error'])
            self.assertEqual(saved.read_bytes(), before)
        finally: target.unlink()
        result, payload = save()
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(list(data.iterdir()), [target])

    def test_fps_cursor_and_saved_speed_reach_actual_child(self):
        config = self.root / 'presentation.ini'
        config.write_text('[launcher]\nfps_limit=144\ncursor_scale=150\nno_limit=1\n', encoding='utf-8')
        before = config.read_bytes()
        env = self.winenv.copy()
        for key in ('PS2_PRESENT_FPS', 'PS2_CURSOR_SCALE'):
            env[key] = 'hostile-inherited-value'
            env['WSLENV'] += ':' + key
        for fps in ('0', '30', '60', '144', '2147483647'):
            result, payload = self.call('--dry-run', '--config', builder.winpath(config), '--fps-limit', fps, '--cursor-scale', '200', env=env)
            self.assertEqual(result.returncode, 0, payload)
            self.assertEqual(payload['environment']['PS2_PRESENT_FPS'], fps)
            self.assertEqual(payload['environment']['PS2_CURSOR_SCALE'], '200')
            self.assertEqual(payload['environment']['PS2_NO_LIMIT'], '1')
        data = self.root / 'presentation-child'
        result, payload = self.call('--config', builder.winpath(config), '--user-data', builder.winpath(data), env=env)
        self.assertEqual(result.returncode, 37, payload)
        observed = json.loads((data / 'logs' / Path(payload['log'].replace('\\', '/')).name).read_text(encoding='utf-8'))['environment']
        self.assertEqual((observed['PS2_PRESENT_FPS'], observed['PS2_CURSOR_SCALE'], observed['PS2_NO_LIMIT']), ('144', '150', '1'))
        self.assertEqual(config.read_bytes(), before)
        result, payload = self.call('--dry-run', env=env)
        self.assertEqual((payload['environment']['PS2_PRESENT_FPS'], payload['environment']['PS2_CURSOR_SCALE']), ('60', 'auto'))
        for args in [('--fps-limit', '-1'), ('--fps-limit', '2147483648'), ('--fps-limit', '60x'),
                     ('--fps-limit', ''), ('--cursor-scale', '125'), ('--cursor-scale', 'AUTO'),
                     ('--fps-limit', '60', '--fps-limit', '60')]:
            result, payload = self.call('--dry-run', *args)
            self.assertEqual(result.returncode, 2, payload)
        config.write_text('[launcher]\nno_limit=2\n', encoding='utf-8')
        result, payload = self.call('--dry-run', '--config', builder.winpath(config))
        self.assertEqual(result.returncode, 2, payload)

    def test_explicit_component_directory_reaches_child(self):
        bundle = make_bundle(self.fixture / 'explicit 日本 данные')
        elf, layout = bundle / 'boot.elf', bundle / 'disc.at1layout'
        args = [builder.winpath(elf), '--disc', builder.winpath(layout)]
        result, payload = self.call('--dry-run', '--game-data', bundle.name)
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['argv'][1:4], args)
        data = self.root / 'component-user'
        self.assertFalse(data.exists())
        result, payload = self.call('--game-data', builder.winpath(bundle), '--user-data', builder.winpath(data))
        self.assertEqual(result.returncode, 37, payload)
        self.assertEqual(payload['source_kind'], 'game-data')
        log = data / 'logs' / Path(payload['log'].replace('\\', '/')).name
        self.assertEqual(json.loads(log.read_text(encoding='utf-8'))['argv'][1:4], args)

    def test_incomplete_or_malformed_explicit_component_directory_never_falls_back(self):
        bundle = make_bundle(self.root / 'invalid components')
        elf, layout = bundle / 'boot.elf', bundle / 'disc.at1layout'
        # A PAK next to an absent or bad layout is never tried, even with a
        # valid packaged bundle available at the default path.
        pak = bundle / 'disc.at1pak'
        pak.write_bytes(b'AT1PAK01retired fixture')
        data = self.root / 'must-not-create-bad-components'
        for member, contents, fragment in [(layout, None, 'disc.at1layout required'),
                                            (layout, pak.read_bytes(), 'AT1LAY01'),
                                            (layout, b'AT1LAY01x\n', 'AT1LAY01'),
                                            (elf, None, 'boot.elf and disc.at1layout'),
                                            (elf, b'not an ELF', 'size outside'),
                                            (elf, b'x' * len(ELF), 'ELF32'),
                                            (elf, ELF[:-1] + b'x', 'source-mismatch')]:
            with self.subTest(member=member.name, fragment=fragment):
                before = member.read_bytes()
                try:
                    if contents is None:
                        member.unlink()
                    else:
                        member.write_bytes(contents)
                    result, payload = self.call('--game-data', builder.winpath(bundle), '--user-data', builder.winpath(data))
                    self.assertEqual(result.returncode, 2, payload)
                    self.assertIn(fragment, payload['error'])
                    self.assertFalse(payload['launched'])
                    self.assertFalse(data.exists())
                finally:
                    member.write_bytes(before)


    def test_retired_iso_cli_and_configs_refuse_even_with_valid_components(self):
        config = self.root / 'retired-iso.ini'
        player = self.root / 'retired-iso-settings'
        player.mkdir()
        prefs = player / 'player-settings.ini'
        override = ['--game-data', 'game-data']
        for args, fragment in [(('--iso', 'game.iso', *override), '--iso is retired'),
                               (('--config', builder.winpath(config), *override), 'iso= is retired'),
                               (('--user-data', builder.winpath(player), *override), 'iso= is retired')]:
            with self.subTest(args=args):
                for p in (config, prefs):
                    p.write_text('[launcher]\niso=game.iso\n', encoding='utf-8')
                result, payload = self.call('--dry-run', *args)
                self.assertEqual(result.returncode, 2, payload)
                self.assertIn(fragment, payload['error'])
                self.assertFalse(payload['launched'])
                self.assertEqual(list(player.iterdir()), [prefs])
                self.assertEqual(prefs.read_bytes(), b'[launcher]\niso=game.iso\n')
        for p in (config, prefs):
            p.write_bytes(b'[launcher]\niso=\ngame_data=\n')
        result, payload = self.call('--validate', '--config', builder.winpath(config), '--user-data', builder.winpath(player))
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(prefs.read_bytes(), b'[launcher]\niso=\ngame_data=\n')

    def test_iso_only_and_pak_only_bundles_refuse_autodetect(self):
        root = self.root / 'retired standalone'; root.mkdir()
        exe = root / self.exe.name
        shutil.copy2(self.exe, exe)
        iso = root / 'game.iso'
        iso.write_bytes(b'retired image fixture; must not be read')
        for expected in ('game-data must be an existing directory', 'disc.at1layout required'):
            result, payload = native_json(exe, '--validate', env=self.winenv)
            self.assertEqual(result.returncode, 2, payload)
            self.assertIn(expected, payload['error'])
            self.assertFalse(payload['launched'])
            if expected.startswith('game-data must'):
                bundle = make_bundle(root / 'game-data')
                (bundle / 'disc.at1layout').unlink()
                (bundle / 'disc.at1pak').write_bytes(b'AT1PAK01retired fixture')
        self.assertEqual(iso.read_bytes(), b'retired image fixture; must not be read')
        self.assertFalse((root / 'user-data').exists())

    def test_player_overlay_location_cli_precedence_and_preservation(self):
        anchor = self.root / 'player-anchor'; anchor.mkdir()
        selected = self.root / 'chosen player'; selected.mkdir()
        config = self.root / 'player-defaults.ini'
        config.write_text('[launcher]\nuser_data=' + builder.winpath(anchor) + '\n', encoding='utf-8')
        (anchor / 'player-location.ini').write_text('[launcher]\nuser_data=' + builder.winpath(selected) + '\n', encoding='utf-8')
        prefs = selected / 'player-settings.ini'
        prefs.write_text('[launcher]\nprofile=custom\nwidth=1600\nheight=1000\nrender_percent=150\nfullscreen=1\nfps_limit=165\ncursor_scale=200\nno_limit=1\n', encoding='utf-8')
        card = selected / 'card.ps2'; card.write_bytes(b'isolated-card-sentinel')
        before = {p: p.read_bytes() for p in (config, prefs, card, anchor / 'player-location.ini')}
        result, payload = self.call('--dry-run', '--config', builder.winpath(config))
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['user_data'], builder.winpath(selected))
        e = payload['environment']
        self.assertEqual([e[k] for k in ('PS2_WINDOW_WIDTH','PS2_WINDOW_HEIGHT','PS2_RENDER_PERCENT','PS2_PRESENT_FPS','PS2_CURSOR_SCALE','PS2_NO_LIMIT')], ['1600','1000','150','165','200','1'])
        result, payload = self.call('--dry-run', '--config', builder.winpath(config), '--profile', 'desktop-fhd', '--fps-limit', '30', '--cursor-scale', 'auto')
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual((payload['environment']['PS2_WINDOW_WIDTH'], payload['environment']['PS2_PRESENT_FPS']), ('1920', '30'))
        result, payload = self.call('--dry-run', '--config', builder.winpath(config), '--user-data', builder.winpath(anchor))
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['user_data'], builder.winpath(anchor))
        self.assertEqual(payload['environment']['PS2_NO_LIMIT'], '0')
        self.assertEqual({p: p.read_bytes() for p in before}, before)
        self.assertFalse((anchor / 'logs').exists())
        self.assertFalse((selected / 'logs').exists())
        prefs.write_text('[launcher]\nuser_data=not-allowed-recursive-location\n', encoding='utf-8')
        result, payload = self.call('--dry-run', '--config', builder.winpath(config))
        self.assertEqual(result.returncode, 2, payload)
        self.assertIn('unsupported player setting', payload['error'])

    def test_player_settings_reparse_and_component_overlap_guards(self):
        data = self.root / 'prefs-link'; data.mkdir()
        outside = self.root / 'unowned-prefs.ini'; outside.write_text('[launcher]\nfps_limit=144\n', encoding='utf-8')
        link = data / 'player-settings.ini'; os.symlink(outside, link)
        try:
            result, payload = self.call('--dry-run', '--user-data', builder.winpath(data))
            self.assertEqual(result.returncode, 2, payload)
            self.assertIn('symlinks/junctions', payload['error'])
            self.assertEqual(outside.read_text(encoding='utf-8'), '[launcher]\nfps_limit=144\n')
            self.assertFalse((data / 'logs').exists())
        finally: link.unlink()
        bundle = make_bundle(self.root / 'guard game-data')
        result, payload = native_json(self.exe, '--dry-run', '--game-data', builder.winpath(bundle), '--user-data', builder.winpath(bundle / 'new-player'), env=self.winenv)
        self.assertEqual(result.returncode, 2, payload)
        self.assertIn('overlap', payload['error'])
        self.assertFalse((bundle / 'new-player').exists())

    def test_readonly_packaged_component_validation_no_writes(self):
        elf, layout = self.bundle / 'boot.elf', self.bundle / 'disc.at1layout'
        before = {p: (p.stat().st_mtime_ns, p.read_bytes()) for p in (elf, layout)}
        result, payload = self.call('--validate')
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['source_kind'], 'game-data')
        self.assertEqual(payload['elf_sha256'], SYNTHETIC_HASH)
        self.assertEqual(payload['boot2'], 'SLPS_256.04')
        self.assertEqual(payload['boot_elf'], builder.winpath(elf))
        self.assertEqual(payload['disc_layout'], builder.winpath(layout))
        self.assertEqual(payload['elf_bytes'], len(ELF))
        self.assertEqual(payload['bytes_read'], len(ELF))
        self.assertNotIn('iso', payload)
        self.assertNotIn('iso_bytes', payload)
        self.assertFalse(payload['launched'])
        self.assertFalse((self.fixture / 'user-data').exists())
        self.assertEqual({p: (p.stat().st_mtime_ns, p.read_bytes()) for p in before}, before)

    def test_component_source_refuses_reparse_paths(self):
        for name in ('boot.elf', 'disc.at1layout', 'directory'):
            with self.subTest(name=name):
                outside = make_bundle(self.root / ('real-' + name))
                if name == 'directory':
                    data = self.root / 'linked-source'
                    os.symlink(outside, data, target_is_directory=True)
                else:
                    data = make_bundle(self.root / ('linked-' + name))
                    (data / name).unlink()
                    os.symlink(outside / name, data / name)
                path = builder.winpath(data.parent) + '\\' + data.name
                for mode in ('--validate', '--dry-run'):
                    result, payload = self.call(mode, '--game-data', path)
                    self.assertEqual(result.returncode, 2, payload)
                    self.assertIn('symlinks/junctions', payload['error'])
                    self.assertFalse(payload['launched'])
                self.assertFalse((self.fixture / 'user-data').exists())

    def test_native_default_routes_source_bound_options_without_gs(self):
        config = self.root / 'native-default.ini'
        config.write_text('[launcher]\n', encoding='utf-8')
        result, payload = self.call('--dry-run', '--config', builder.winpath(config), '--widescreen', '1', '--skip-opening', '1')
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['renderer'], 'native')
        self.assertEqual(payload['language'], 'japanese')
        self.assertNotIn('PS2_AT1_TEXT_PACKAGE', payload['environment'])
        self.assertEqual(payload['environment']['PS2_AT1_NATIVE_BATTLE_NUMBERS'], '1')
        self.assertEqual(payload['environment']['PS2_PC_DEFAULT_CARD'], '1')
        self.assertNotIn('PS2_GS', payload['environment'])
        self.assertNotIn('PS2_GS_BACKEND', payload['environment'])
        self.assertEqual(payload['environment']['PS2_NO_LIMIT'], '0')
        self.assertNotIn('PS2_PCSX2_GS_DLL', payload['environment'])
        self.assertNotIn('PS2_NATIVE_TEXTURES', payload['environment'])
        self.assertIn('--widescreen', payload['argv'])
        self.assertIn('--skip-title-opening', payload['argv'])
        self.assertFalse(payload['launched'])

    def test_native_declared_texture_pack_never_silently_ignored(self):
        textures = self.root / 'native HD путь 空/SLUS-21445/replacements'
        textures.mkdir(parents=True)
        for source in ('cli', 'ini'):
            with self.subTest(source=source):
                args = ['--textures', builder.winpath(textures)]
                if source == 'ini':
                    config = self.root / 'native-hd.ini'
                    config.write_text('[launcher]\ntextures=' + builder.winpath(textures) + '\n', encoding='utf-8')
                    args = ['--config', builder.winpath(config)]
                result, payload = self.call('--dry-run', *args)
                self.assertEqual(result.returncode, 0, payload)
                self.assertEqual(payload['renderer'], 'native')
                self.assertEqual(payload['environment']['PS2_NATIVE_TEXTURES'], builder.winpath(textures))
                self.assertNotIn('PS2_PCSX2_GS_TEXTURES', payload['environment'])
                self.assertNotIn('PS2_PCSX2_GS_DLL', payload['environment'])
                self.assertFalse((self.fixture / 'user-data').exists())
        result, payload = self.call('--dry-run', '--textures', builder.winpath(textures / 'absent'))
        self.assertEqual(result.returncode, 2)
        self.assertIn('existing directory', payload['error'])
        result, payload = self.call('--dry-run', '--textures', builder.winpath(textures), '--user-data', builder.winpath(textures / 'data'))
        self.assertEqual(result.returncode, 2)
        self.assertIn('must not overlap', payload['error'])

    def test_q38_wall_pack_accepts_edited_artwork_but_rejects_invalid_dds(self):
        root = self.root / 'q38-modified-walls'
        root.mkdir()
        exe = root / 'ArTonelico.exe'
        shutil.copy2(self.exe, exe)
        exe.chmod(0o755)
        make_bundle(root / 'game-data')
        config = root / 'use-installed-walls.ini'
        config.write_text('[launcher]\nwall_textures=installed\n', encoding='utf-8')
        pack = root / 'Q38-Wall-Textures'
        textures = pack / 'replacements'
        textures.mkdir(parents=True)
        (pack / 'manifest.json').write_text('{}\n', encoding='utf-8')
        names = ('94267fbc865d69a-2d95cb0f088b0fa7-0000221b.dds',
                 '30436e07a974b473-2d95cb0f088b0fa7-0000221b.dds',
                 '25bded2d9a186ef0-2d95cb0f088b0fa7-00002213.dds')
        header = bytearray(128)
        struct.pack_into('<4s5I', header, 0, b'DDS ', 124, 0x100f, 1, 1, 4)
        struct.pack_into('<8I', header, 76, 32, 0x41, 0, 32,
                         0xff, 0xff00, 0xff0000, 0xff000000)
        struct.pack_into('<I', header, 108, 0x1000)
        for red, name in enumerate(names, 1):
            (textures / name).write_bytes(header + bytes((red, 2, 3, 255)))

        def plan(*extra):
            result, payload = native_json(exe, '--dry-run', '--config', builder.winpath(config), *extra,
                                          env=self.winenv, cwd=self.root)
            self.assertEqual(result.returncode, 0, payload)
            return payload['environment']

        self.assertEqual(plan()['PS2_NATIVE_TEXTURES'], builder.winpath(textures))
        edited = textures / names[0]
        edited.write_bytes(header + bytes((255, 3, 2, 1)))
        self.assertEqual(plan()['PS2_NATIVE_TEXTURES'], builder.winpath(textures))
        self.assertNotIn('PS2_NATIVE_TEXTURES', plan('--no-hd'))
        unrelated = textures / 'extra.dds'
        unrelated.write_bytes(edited.read_bytes())
        self.assertNotIn('PS2_NATIVE_TEXTURES', plan())
        unrelated.unlink()
        edited.write_bytes(header + b'\xff')  # truncated payload
        self.assertNotIn('PS2_NATIVE_TEXTURES', plan())
        edited.write_bytes(b'NOT ' + header[4:] + bytes(4))
        self.assertNotIn('PS2_NATIVE_TEXTURES', plan())

    def test_native_hd_pack_actual_child_environment_is_explicit(self):
        textures = self.root / 'native HD actual/SLUS-21445/replacements'
        textures.mkdir(parents=True)
        env = self.winenv.copy()
        env['PS2_NATIVE_TEXTURES'] = 'intentional-unowned-inherited-pack'
        env['WSLENV'] += ':PS2_NATIVE_TEXTURES'
        for enabled in (True, False):
            with self.subTest(enabled=enabled):
                data = self.root / ('native-hd-enabled' if enabled else 'native-hd-disabled')
                args = ['--user-data', builder.winpath(data)]
                if enabled: args += ['--textures', builder.winpath(textures)]
                result, payload = self.call(*args, env=env)
                self.assertEqual(result.returncode, 37, payload)
                log = data / 'logs' / Path(payload['log'].replace('\\', '/')).name
                observed = json.loads(log.read_text(encoding='utf-8'))['environment']
                self.assertEqual(observed['PS2_NATIVE_TEXTURES'], builder.winpath(textures) if enabled else '')
                self.assertEqual(observed['PS2_PCSX2_GS_TEXTURES'], '')
                self.assertEqual(observed['PS2_PCSX2_GS_DLL'], '')
                self.assertEqual(observed['PS2_GS'], '')

    def test_no_hd_overrides_ini_without_editing_it_or_leaking_inherited_pack(self):
        config = self.root / 'no-hd.ini'
        textures = self.root / 'disabled pack need not exist'
        env = self.winenv.copy()
        for key in ('PS2_NATIVE_TEXTURES', 'PS2_PCSX2_GS_TEXTURES'):
            env[key] = 'intentional-inherited-pack'
            env['WSLENV'] += ':' + key
        for renderer in ('native',):
            with self.subTest(renderer=renderer):
                config.write_text('[launcher]\ntextures=' + builder.winpath(textures) + '\n', encoding='utf-8')
                before = config.read_bytes()
                args = ['--config', builder.winpath(config), '--no-hd']
                result, payload = self.call('--dry-run', *args, env=env)
                self.assertEqual(result.returncode, 0, payload)
                self.assertEqual(payload['renderer'], renderer)
                for key in ('PS2_NATIVE_TEXTURES', 'PS2_PCSX2_GS_TEXTURES'):
                    self.assertEqual(payload['environment'].get(key, ''), '')
                data = self.root / ('no-hd-actual-' + renderer)
                result, payload = self.call(*args, '--user-data', builder.winpath(data), env=env)
                self.assertEqual(result.returncode, 37, payload)
                log = data / 'logs' / Path(payload['log'].replace('\\', '/')).name
                observed = json.loads(log.read_text(encoding='utf-8'))['environment']
                self.assertEqual(observed['PS2_NATIVE_TEXTURES'], '')
                self.assertEqual(observed['PS2_PCSX2_GS_TEXTURES'], '')
                self.assertEqual(config.read_bytes(), before)

    def test_no_hd_conflicts_duplicates_and_current_help(self):
        for args in (['--no-hd', '--textures', 'unused'], ['--textures', 'unused', '--no-hd']):
            result, payload = self.call('--dry-run', *args)
            self.assertEqual(result.returncode, 2)
            self.assertIn('--no-hd conflicts with --textures', payload['error'])
        result, payload = self.call('--dry-run', '--no-hd', '--no-hd')
        self.assertEqual(result.returncode, 2)
        self.assertIn('duplicate argument', payload['error'])
        result = run([self.production, '--help'], env=self.winenv)
        self.assertEqual(result.returncode, 0)
        self.assertIn('--no-hd', result.stdout)
        self.assertNotIn('HD replacement packs require pcsx2', result.stdout)

    def test_no_limit_is_explicit_per_run_and_reaches_native_child(self):
        config = self.root / 'no-limit.ini'
        config.write_text('[launcher]\n', encoding='utf-8')
        before = config.read_bytes()
        env = self.winenv.copy()
        env['PS2_NO_LIMIT'] = '1'
        env['WSLENV'] += ':PS2_NO_LIMIT'
        for enabled in (False, True):
            args = ['--config', builder.winpath(config)] + (['--no-limit'] if enabled else [])
            result, payload = self.call('--dry-run', *args, env=env)
            self.assertEqual(result.returncode, 0, payload)
            self.assertEqual(payload['environment']['PS2_NO_LIMIT'], '1' if enabled else '0')
            self.assertEqual(payload['environment']['PS2_EE_LIVE'], '0')
            self.assertEqual(payload['environment']['PS2_VU_LIVE'], '0')
            data = self.root / ('no-limit-actual-' + str(enabled))
            result, payload = self.call(*args, '--user-data', builder.winpath(data), env=env)
            self.assertEqual(result.returncode, 37, payload)
            log = data / 'logs' / Path(payload['log'].replace('\\', '/')).name
            observed = json.loads(log.read_text(encoding='utf-8'))['environment']
            self.assertEqual(observed['PS2_NO_LIMIT'], '1' if enabled else '0')
            self.assertEqual(config.read_bytes(), before)
        result, payload = self.call('--dry-run', '--no-limit', '--no-limit')
        self.assertEqual(result.returncode, 2)
        self.assertIn('duplicate argument', payload['error'])

    def test_retired_renderer_scale_and_frontend_options_are_rejected(self):
        for args in [('--renderer', 'native'), ('--renderer', 'pcsx2'), ('--scale', '4'), ('--frontend',)]:
            with self.subTest(args=args):
                result, payload = self.call('--dry-run', *args)
                self.assertEqual(result.returncode, 2, payload)
                self.assertFalse(payload['launched'])
                self.assertFalse((self.fixture / 'user-data').exists())

    def test_retired_video_ini_upgrade_preserves_files_and_cli_precedence(self):
        data = self.root / 'old-video-player'; data.mkdir()
        config = self.root / 'old-video-defaults.ini'
        config.write_text('[launcher]\nrenderer=pcsx2\nscale=2\nrender_percent=150\n', encoding='utf-8')
        prefs = data / 'player-settings.ini'
        prefs.write_text('[launcher]\nrenderer=native\nscale=6\nfps_limit=144\n', encoding='utf-8')
        before = {p: p.read_bytes() for p in (config, prefs)}
        for extra, percent in [((), '150'), (('--render-percent', '75'), '75')]:
            result, payload = self.call('--dry-run', '--config', builder.winpath(config),
                                        '--user-data', builder.winpath(data), *extra)
            self.assertEqual(result.returncode, 0, payload)
            self.assertEqual(payload['renderer'], 'native')
            self.assertEqual(payload['environment']['PS2_RENDER_PERCENT'], percent)
            self.assertEqual(payload['environment']['PS2_PRESENT_FPS'], '144')
            self.assertNotIn('PS2_SCALE', payload['environment'])
            self.assertIn('Ignoring retired INI renderer=pcsx2', result.stderr)
            self.assertIn('Ignoring retired INI scale=6', result.stderr)
        self.assertEqual({p: p.read_bytes() for p in before}, before)
        self.assertFalse((data / 'logs').exists())
        config.write_text('[launcher]\nrenderer=pcsx2\nscale=6\n', encoding='utf-8')
        result, payload = self.call('--dry-run', '--config', builder.winpath(config),
                                    '--user-data', builder.winpath(data))
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['environment']['PS2_RENDER_PERCENT'], '100')
        for invalid in ('renderer=gpu', 'scale=7', 'scale=2\nscale=4'):
            prefs.write_text('[launcher]\n' + invalid + '\n', encoding='utf-8')
            result, payload = self.call('--dry-run', '--config', builder.winpath(config),
                                        '--user-data', builder.winpath(data), '--render-percent', '100')
            self.assertEqual(result.returncode, 2, payload)
            self.assertFalse(payload['launched'])

    def test_location_record_cannot_hide_retired_video_keys(self):
        anchor = self.root / 'old-video-location'; anchor.mkdir()
        config = self.root / 'old-video-location-defaults.ini'
        config.write_text('[launcher]\nuser_data=' + builder.winpath(anchor) + '\n', encoding='utf-8')
        record = anchor / 'player-location.ini'
        for text in ('renderer=pcsx2', 'user_data=isolated-player\nscale=4'):
            record.write_text('[launcher]\n' + text + '\n', encoding='utf-8')
            result, payload = self.call('--dry-run', '--config', builder.winpath(config))
            self.assertEqual(result.returncode, 2, payload)
            self.assertIn('invalid player location record', payload['error'])
            self.assertFalse(payload['launched'])
        self.assertFalse((anchor / 'logs').exists())

    def test_native_snapshot_contract_and_explicit_options(self):
        data = self.root / 'native snapshots'; data.mkdir()
        shot = data / 'closing.ppm'
        result, payload = self.call('--dry-run', '--user-data', builder.winpath(data), '--snapshot', builder.winpath(shot))
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['environment']['PS2_NATIVE_SNAPSHOT'], builder.winpath(shot))
        self.assertNotIn('PS2_PCSX2_GS_SNAPSHOT', payload['environment'])
        for key, value in [('--renderer', 'unknown'), ('--widescreen', '2'), ('--skip-opening', '-1')]:
            result, payload = self.call('--dry-run', key, value)
            self.assertEqual(result.returncode, 2, payload)

    def test_production_rejects_synthetic_component_elf_no_bypass(self):
        result, payload = self.call('--validate', '--game-data', builder.winpath(self.bundle),
                                    '--frames', '1200', '--press', '600:start:6', '--silent', production=True)
        self.assertEqual(result.returncode, 2)
        self.assertIn('source-mismatch', payload['error'])
        self.assertIn(EXPECTED_ELF, payload['error'])
        self.assertIn(SYNTHETIC_HASH, payload['error'])
        self.assertFalse(payload['launched'])
        result, payload = self.call('--validate', '--accept-sha256', SYNTHETIC_HASH, production=True)
        self.assertEqual(result.returncode, 2)
        self.assertIn('unknown argument', payload['error'])

    def test_custom_positive_int32_dimensions_above_8k_plan_only(self):
        for width, height in [('15360', '8640'), ('2147483647', '2147483647'), ('1', '1')]:
            result, payload = self.call('--dry-run', '--profile', 'custom', '--width', width, '--height', height, '--render-percent', '100')
            self.assertEqual(result.returncode, 0, payload)
            self.assertEqual(payload['environment']['PS2_WINDOW_WIDTH'], width)
            self.assertEqual(payload['environment']['PS2_WINDOW_HEIGHT'], height)
            self.assertFalse(payload['launched'])
        for key, value in [('--width', '0'), ('--height', '-1'), ('--width', '2147483648'), ('--height', '1x')]:
            args = {'--width': '15360', '--height': '8640'}
            args[key] = value
            result, payload = self.call('--dry-run', '--profile', 'custom', '--width', args['--width'], '--height', args['--height'], '--render-percent', '100')
            self.assertEqual(result.returncode, 2, payload)
            self.assertIn(key[2:], payload['error'])
        self.assertFalse((self.fixture / 'user-data').exists())

    def test_diagnostic_plans_formats_and_no_mutation(self):
        data = self.root / 'diagnostic планы 空'
        data.mkdir()
        snapshot = data / 'closing кадр.ppm'
        common = ['--user-data', builder.winpath(data), '--frames', '1200', '--press', '0:start',
                  '--press', '900:cross+lup:12', '--snapshot', builder.winpath(snapshot), '--silent']
        before = sorted(p.relative_to(data).as_posix() for p in data.rglob('*'))
        for mode in ('--validate', '--dry-run'):
            result, payload = self.call(mode, *common)
            self.assertEqual(result.returncode, 0, payload)
            self.assertFalse(payload['launched'])
            self.assertEqual(sorted(p.relative_to(data).as_posix() for p in data.rglob('*')), before)
        self.assertEqual(payload['argv'][-6:], ['--frames', '1200', '--press', '0:start', '--press', '900:cross+lup:12'])
        self.assertEqual(payload['environment']['PS2_NATIVE_SNAPSHOT'], builder.winpath(snapshot))
        self.assertEqual(payload['environment']['SDL_AUDIODRIVER'], 'dummy')
        self.assertEqual(payload['environment']['PS2_NO_LIMIT'], '0')
        # uint64 is checked without float/int32 truncation; never launch this bound.
        result, payload = self.call('--dry-run', '--frames', '18446744073709551615', '--press', '18446744073709551614:cross:1')
        self.assertEqual(result.returncode, 0, payload)
        self.assertIn('18446744073709551615', payload['argv'])
        bad = [['--silent'], ['--frames'], ['--frames', '0'], ['--frames', '-1'], ['--frames', '+2'],
               ['--frames', '18446744073709551616'], ['--frames', '1x'], ['--frames', '1', '--frames', '2'],
               ['--press'], ['--press', 'start'], ['--press', ':start'], ['--press', '-1:start'],
               ['--press', '1:START'], ['--press', '1:unknown'], ['--press', '1:+start'], ['--press', '1:start+'],
               ['--press', '1:cross++start'], ['--press', '1:cross:'], ['--press', '1:cross:0'],
               ['--press', '1:cross:-1'], ['--press', '1:cross:4294967296'], ['--press', '1:cross:2:3'],
               ['--press', '18446744073709551616:cross'], ['--press', '18446744073709551615:cross:1'],
               ['--snapshot'], ['--snapshot', ''], ['--silent', '--silent', '--frames', '1'],
               ['--snapshot', builder.winpath(snapshot), '--snapshot', builder.winpath(snapshot)],
               ['--no-limit', '--no-limit'], ['--sdk', 'anything']]
        for args in bad:
            with self.subTest(args=args):
                result, payload = self.call('--dry-run', '--user-data', builder.winpath(data), *args)
                self.assertEqual(result.returncode, 2, payload)
                self.assertFalse(payload['launched'])
                self.assertEqual(sorted(p.relative_to(data).as_posix() for p in data.rglob('*')), before)
        self.assertFalse((self.fixture / 'user-data').exists())

    def test_scene_replay_requires_bounded_opt_in_and_no_hd(self):
        key = 'PS2_GPU_REPLAY_VERIFY'
        data = self.root / 'scene replay данные'
        data.mkdir()
        scene = builder.winpath(data / 'scene.json')
        base = ('--dry-run', '--user-data', builder.winpath(data))
        ret, plan = self.call(*base)
        self.assertEqual(ret.returncode, 0, plan)
        self.assertNotIn(key, plan['environment'])
        opt = ('--scene-capture', scene, '--no-hd', '--frames', '1300')
        ret, plan = self.call(*base, *opt, '--qa-scene-replay', '001200')
        self.assertEqual(ret.returncode, 0, plan)
        self.assertEqual(plan['environment'][key], '1200')
        self.assertEqual(plan['environment']['PS2_SCENE_CAPTURE'], scene)
        midpoint_key = 'PS2_GPU_MIDPOINT_OUTPUT'
        self.assertNotIn(midpoint_key, plan['environment'])
        present_key = 'PS2_GPU_MIDPOINT_PRESENT'
        self.assertNotIn(present_key, plan['environment'])
        ret, plan = self.call(*base, *opt, '--qa-midpoint-present')
        self.assertEqual(ret.returncode, 2, plan)
        ret, plan = self.call(*base, *opt, '--qa-scene-replay', '1200', '--qa-midpoint-present')
        self.assertEqual(ret.returncode, 0, plan)
        self.assertEqual(plan['environment'][present_key], '1')
        file = data / 'owned midpoint.ppm'
        path = builder.winpath(file)
        ret, plan = self.call(*base, *opt, '--qa-scene-replay', '1200', '--qa-midpoint-output', path)
        self.assertEqual(ret.returncode, 0, plan)
        self.assertEqual(plan['environment'][midpoint_key], path)
        for options in [
            (*opt, '--qa-midpoint-output', path),
            (*opt, '--qa-scene-replay', '1200', '--qa-midpoint-output', builder.winpath(self.root / 'outside.ppm')),
            (*opt, '--qa-scene-replay', '1200', '--qa-midpoint-output', builder.winpath(data / 'wrong.txt')),
        ]:
            ret, plan = self.call(*base, *options)
            self.assertEqual(ret.returncode, 2, plan)
            self.assertFalse(list(data.iterdir()))
        for options, frame in [(opt, '1'), (opt, '1300'), (opt, '9999999999999999999'),
                               (opt[:2] + opt[3:], '1200'), (opt[2:], '1200'),
                               (opt + ('--snapshot', builder.winpath(data / 'raster.ppm')), '1200')]:
            with self.subTest(options=options, frame=frame):
                ret, plan = self.call(*base, *options, '--qa-scene-replay', frame)
                self.assertEqual(ret.returncode, 2, plan)
                self.assertFalse(list(data.iterdir()))
        self.assertFalse(list(data.iterdir()))
        file.write_bytes(b'keep previous comparison')
        ret, plan = self.call(*base, *opt, '--qa-scene-replay', '1200', '--qa-midpoint-output', path)
        self.assertEqual(ret.returncode, 2, plan)
        self.assertIn('overwrite', plan['error'])
        self.assertEqual(file.read_bytes(), b'keep previous comparison')

    def test_original_music_cue_is_explicit_and_bounded(self):
        key = 'PS2_AT1_QA_ORIGINAL_MUSIC_CUE'
        ret, payload = self.call('--dry-run', '--qa-original-music-cue', '00')
        self.assertEqual(ret.returncode, 0, payload)
        self.assertEqual(payload['environment'][key], '0')
        ret, payload = self.call('--dry-run')
        self.assertEqual(ret.returncode, 0, payload)
        self.assertNotIn(key, payload['environment'])
        for val in ('-1', '2147483648', '0x1', ''):
            ret, payload = self.call('--dry-run', '--qa-original-music-cue', val)
            self.assertEqual(ret.returncode, 2, payload)
        pack_dir = self.root / 'cue-other-music'
        pack_dir.mkdir()
        manifest = pack_dir / 'tracks.txt'
        manifest.write_text('synthetic launch-plan input', encoding='utf8')
        ret, payload = self.call('--dry-run', '--qa-original-music-cue', '0',
                                 '--music-pack', builder.winpath(manifest))
        self.assertEqual(ret.returncode, 2, payload)
        self.assertIn('requires the original soundtrack', payload['error'])
        self.assertFalse((self.fixture / 'user-data').exists())

    def test_native_adx_qa_is_separate_and_explicit(self):
        original = 'PS2_AT1_QA_ORIGINAL_MUSIC_CUE'
        strict = 'PS2_AT1_QA_REQUIRE_NATIVE_ADX'
        ret, payload = self.call('--dry-run', '--qa-require-native-adx', '0017')
        self.assertEqual(ret.returncode, 0, payload)
        self.assertEqual(payload['environment'][original], '17')
        self.assertEqual(payload['environment'][strict], '1')
        ret, payload = self.call('--dry-run', '--qa-original-music-cue', '17')
        self.assertEqual(ret.returncode, 0, payload)
        self.assertNotIn(strict, payload['environment'])
        ret, payload = self.call('--dry-run', '--qa-original-music-cue', '17', '--qa-require-native-adx', '17')
        self.assertEqual(ret.returncode, 2, payload)
        self.assertIn('select only one music cue QA mode', payload['error'])
        ret, payload = self.call('--dry-run', '--qa-require-native-adx', '-1')
        self.assertEqual(ret.returncode, 2, payload)

    def test_encounter_qa_override_is_explicit(self):
        key = 'PS2_AT1_QA_NO_ENCOUNTER_GS_FALLBACK'
        normal, payload = self.call('--dry-run')
        self.assertEqual(normal.returncode, 0, payload)
        self.assertNotIn(key, payload['environment'])
        qa, payload = self.call('--dry-run', '--qa-native-encounter-only')
        self.assertEqual(qa.returncode, 0, payload)
        self.assertEqual(payload['environment'][key], '1')
        self.assertFalse(payload['launched'])
        self.assertFalse((self.fixture / 'user-data').exists())

    def test_movie_overrides_are_bounded_and_do_not_change_the_default_plan(self):
        result, payload = self.call('--dry-run', '--frames', '600')
        self.assertEqual(result.returncode, 0, payload)
        key = 'PS2_AT1_FMV_MODE'
        self.assertNotIn(key, payload['environment'])
        for option, mode in [('--qa-fmv-whole', 'whole-qa'), ('--qa-fmv-original', 'original')]:
            result, payload = self.call('--dry-run', '--frames', '600', option)
            self.assertEqual(result.returncode, 0, payload)
            self.assertEqual(payload['environment'][key], mode)
            for frames in [(), ('--frames', '36001')]:
                result, payload = self.call('--dry-run', option, *frames)
                self.assertEqual(result.returncode, 2, payload)
                self.assertIn('--frames', payload['error'])
        result, payload = self.call('--dry-run', '--frames', '600', '--qa-fmv-whole', '--qa-fmv-original')
        self.assertEqual(result.returncode, 2, payload)
        self.assertIn('one movie QA mode', payload['error'])

    def test_qa_gpu_backend_is_exact_bounded_and_not_inherited(self):
        key, opt = 'PS2_GPU_BACKEND', '--qa-gpu-backend'
        base, plan = self.call('--dry-run', '--frames', '600')
        self.assertEqual(base.returncode, 0, plan)
        self.assertNotIn(key, plan['environment'])
        for backend in ('vulkan', 'dx12'):
            ret, plan = self.call('--dry-run', '--frames', '36000', opt, backend)
            self.assertEqual(ret.returncode, 0, plan)
            self.assertEqual(plan['environment'][key], backend)
            self.assertFalse(plan['launched'])
        for args in [(opt, 'dx12'), (opt, 'dx12', '--frames', '36001'),
                     (opt, 'dx11', '--frames', '600'), (opt, '', '--frames', '600')]:
            ret, plan = self.call('--dry-run', *args)
            self.assertEqual(ret.returncode, 2, plan)
        self.assertFalse((self.fixture / 'user-data').exists())
        inherited = dict(self.winenv, PS2_GPU_BACKEND='inherited-backend')
        if os.name != 'nt':
            inherited['WSLENV'] += ':PS2_GPU_BACKEND'
        for extra, expected in (((), ''), ((opt, 'dx12'), 'dx12')):
            data = self.root / ('backend callback ' + (expected or 'default'))
            data.mkdir()
            ret, receipt = self.call('--user-data', builder.winpath(data), '--frames', '1', *extra, env=inherited)
            self.assertEqual(ret.returncode, 37, receipt)
            log = data / 'logs' / Path(receipt['log'].replace('\\', '/')).name
            self.assertEqual(json.loads(log.read_text(encoding='utf-8'))['environment'][key], expected)

    def test_game_backend_selection_without_a_frame_limit(self):
        key, opt = 'PS2_GPU_BACKEND', '--gpu-backend'
        inherited = dict(self.winenv, PS2_GPU_BACKEND='inherited-backend')
        if os.name != 'nt':
            inherited['WSLENV'] += ':PS2_GPU_BACKEND'
        for backend, expected in (('dx12', 'dx12'), ('vulkan', 'vulkan'), ('auto', '')):
            dry, plan = self.call('--dry-run', opt, backend, env=inherited)
            self.assertEqual(dry.returncode, 0, plan)
            self.assertEqual(plan['environment'].get(key, ''), expected)
            data = self.root / ('unbounded backend ' + backend)
            data.mkdir()
            ret, receipt = self.call('--user-data', builder.winpath(data), opt, backend, env=inherited)
            self.assertEqual(ret.returncode, 37, receipt)
            log = data / 'logs' / Path(receipt['log'].replace('\\', '/')).name
            self.assertEqual(json.loads(log.read_text(encoding='utf-8'))['environment'][key], expected)
        for args in [(opt, ''), (opt, 'dx11'), (opt, 'dx12', '--frames', '600', '--qa-gpu-backend', 'vulkan')]:
            ret, receipt = self.call('--dry-run', *args)
            self.assertEqual(ret.returncode, 2, receipt)
            self.assertIn('gpu-backend', receipt['error'])

    def test_unclamped_title_control_requires_bounded_capture(self):
        key = 'PS2_AT1_TITLE_ORIGINAL'
        opt = '--qa-title-unclamped'
        data = self.root / 'title samples'
        data.mkdir()
        args = ('--dry-run', '--user-data', builder.winpath(data), '--frames', '1700')
        result, payload = self.call(*args, '--qa-title-original')
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['environment'][key], '1')
        result, payload = self.call(*args, opt)
        self.assertEqual(result.returncode, 2, payload)
        self.assertIn('requires --present-frame', payload['error'])
        capture = ('--present-dir', builder.winpath(data), '--present-frame', '1530')
        result, payload = self.call(*args, *capture, opt)
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['environment'][key], 'unclamped')
        result, payload = self.call(*args, *capture, opt, '--qa-title-original')
        self.assertEqual(result.returncode, 2, payload)
        self.assertIn('one title QA mode', payload['error'])
        self.assertFalse(list(data.iterdir()))

    def test_frame_timing_is_explicit_and_cannot_overwrite(self):
        data = self.root / 'timing данные'
        data.mkdir()
        target = data / 'frame-timing.txt'
        path = builder.winpath(target)
        opts = ('--dry-run', '--user-data', builder.winpath(data))
        result, payload = self.call(*opts, '--frames', '1200', '--frame-timing', path)
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['environment']['PS2_FRAME_LOG'], path)
        self.assertFalse(list(data.iterdir()))
        result, payload = self.call(*opts, '--frames', '1200')
        self.assertEqual(result.returncode, 0, payload)
        self.assertNotIn('PS2_FRAME_LOG', payload['environment'])
        self.assertNotIn('PS2_HITCH_LOG', payload['environment'])
        result, payload = self.call(*opts, '--frames', '1200', '--frame-timing', path, '--hitch-ms', '50')
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['environment']['PS2_HITCH_LOG'], '50')
        self.assertNotIn('PS2_CLUT_OBSERVE_REUSE', payload['environment'])
        result, payload = self.call(*opts, '--frames', '1200', '--frame-timing', path, '--hitch-ms', '50', '--qa-clut-observe')
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['environment']['PS2_CLUT_OBSERVE_REUSE'], '1')
        for diagnostic in [('--frame-timing', path),
                           ('--frames', '1200', '--frame-timing', path, '--qa-clut-observe'),
                           ('--frames', '36001', '--frame-timing', path, '--hitch-ms', '50', '--qa-clut-observe'),
                           ('--frames', '1200', '--frame-timing', path, '--scene-audit', '10,20'),
                           ('--frames', '1200', '--hitch-ms', '50'),
                           ('--frames', '1200', '--frame-timing', path, '--hitch-ms', '39'),
                           ('--frames', '36001', '--frame-timing', path, '--hitch-ms', '50'),
                           ('--frames', '1200', '--frame-timing', builder.winpath(self.root / 'outside.txt')),
                           ('--frames', '1200', '--frame-timing', builder.winpath(data / 'other.json'))]:
            with self.subTest(diagnostic=diagnostic):
                result, payload = self.call(*opts, *diagnostic)
                self.assertEqual(result.returncode, 2, payload)
                self.assertFalse(list(data.iterdir()))
        target.write_bytes(b'previous measurement')
        result, payload = self.call(*opts, '--frames', '1200', '--frame-timing', path)
        self.assertEqual(result.returncode, 2, payload)
        self.assertIn('overwrite', payload['error'])
        self.assertEqual(target.read_bytes(), b'previous measurement')

    def test_snapshot_boundaries_reject_before_launch_mutation(self):
        data = self.root / 'capture owned'
        data.mkdir()
        existing = data / 'existing.ppm'
        existing.write_bytes(b'existing image must survive')
        for target, fragment in [(existing, 'overwrite'), (data / 'nested/closing.ppm', 'existing parent'),
                                 (data / 'closing.png', '.ppm'), (self.bundle / 'disc.at1layout', 'inside user-data'),
                                 (self.root / 'outside.ppm', 'inside user-data'),
                                 (data / '../escape.ppm', 'inside user-data')]:
            with self.subTest(target=target):
                before = {p.relative_to(data).as_posix(): p.read_bytes() for p in data.rglob('*') if p.is_file()}
                result, payload = self.call('--user-data', builder.winpath(data), '--frames', '1200', '--snapshot', builder.winpath(target))
                self.assertEqual(result.returncode, 2, payload)
                self.assertIn(fragment, payload['error'])
                self.assertEqual({p.relative_to(data).as_posix(): p.read_bytes() for p in data.rglob('*') if p.is_file()}, before)
                self.assertFalse((data / 'logs').exists())
        textures = self.root / 'snapshot pack/SLUS-21445/replacements'
        textures.mkdir(parents=True)
        result, payload = self.call('--dry-run', '--user-data', builder.winpath(data), '--textures', builder.winpath(textures),
                                    '--snapshot', builder.winpath(textures / 'closing.ppm'))
        self.assertEqual(result.returncode, 2, payload)
        self.assertFalse((textures / 'closing.ppm').exists())

    def test_explicit_native_diagnostics_fake_child_exit_and_existing_card(self):
        data = self.root / 'capture child данные'
        data.mkdir()
        card = data / 'card.ps2'
        card.write_bytes(b'existing card sentinel')
        snapshot = data / 'closing кадр.ppm'
        result, payload = self.call('--user-data', builder.winpath(data), '--frames', '1200', '--press', '600:start',
                                    '--press', '900:cross+square:8', '--snapshot', builder.winpath(snapshot), '--silent')
        self.assertEqual(result.returncode, 37, payload)
        self.assertEqual(payload['child_exit_code'], 37)
        log = data / 'logs' / Path(payload['log'].replace('\\', '/')).name
        observed = json.loads(log.read_text(encoding='utf-8'))
        self.assertEqual(observed['argv'][-6:], ['--frames', '1200', '--press', '600:start', '--press', '900:cross+square:8'])
        self.assertEqual(observed['environment']['PS2_NATIVE_SNAPSHOT'], builder.winpath(snapshot))
        self.assertEqual(observed['environment']['SDL_AUDIODRIVER'], 'dummy')
        self.assertEqual(observed['environment']['PS2_WINDOW_TITLE'], 'Ar tonelico')
        self.assertEqual(observed['environment']['PS2_NO_LIMIT'], '0')
        self.assertEqual(card.read_bytes(), b'existing card sentinel')
        self.assertTrue((data / 'callback-marker.txt').exists())
        self.assertFalse(snapshot.exists())  # This child observes API only; it is not a GS capture.

    def text_args(self, **overrides):
        values = {'--text-package': self.text_package.name,
                  '--text-mode': 'present'}
        values.update(overrides)
        return [part for key, value in values.items() if value is not None for part in (key, value)]

    def test_optional_text_plan_ini_profiles_and_validation(self):
        for profile, font in [('mplus-rounded-medium', 'mplusrounded1c/MPLUSRounded1c-Medium.ttf'),
                              ('pt-serif-caption', 'ptserifcaption/PT_Serif-Caption-Web-Regular.ttf')]:
            with self.subTest(profile=profile):
                result, payload = self.call('--dry-run', *self.text_args(**{'--text-font-profile': profile}))
                self.assertEqual(result.returncode, 0, payload)
                env = payload['environment']
                self.assertEqual(env['PS2_AT1_TEXT_PACKAGE'], builder.winpath(self.text_package))
                self.assertNotIn('PS2_AT1_TEXT_SOURCE', env)
                self.assertEqual(env['PS2_AT1_TEXT_MODE'], 'present')
                self.assertEqual(env['PS2_AT1_TEXT_FONT_PROFILE'], profile)
                self.assertEqual(env['PS2_AT1_TEXT_FONT'], builder.winpath(self.fixture / 'assets/fonts' / font))
                self.assertEqual(env['PS2_AT1_TEXT_PROPORTIONAL'], '1')
                self.assertFalse(payload['launched'])
        config = self.root / 'text settings.ini'
        config.write_text('[launcher]\ntext_package=' + self.text_package.name +
                          '\ntext_mode=observe\ntext_font_profile=pt-serif-caption\ntext_proportional=0\n', encoding='utf-8')
        result, payload = self.call('--dry-run', '--config', builder.winpath(config))
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['environment']['PS2_AT1_TEXT_MODE'], 'observe')
        self.assertEqual(payload['environment']['PS2_AT1_TEXT_PROPORTIONAL'], '0')
        result, payload = self.call('--dry-run', '--config', builder.winpath(config), '--text-mode', 'present',
                                    '--text-font-profile', 'mplus-rounded-medium', '--text-proportional', '1')
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['environment']['PS2_AT1_TEXT_MODE'], 'present')
        self.assertEqual(payload['environment']['PS2_AT1_TEXT_FONT_PROFILE'], 'mplus-rounded-medium')
        self.assertEqual(payload['environment']['PS2_AT1_TEXT_PROPORTIONAL'], '1')
        result, payload = self.call('--validate', *self.text_args())
        self.assertEqual(result.returncode, 0, payload)
        self.assertFalse((self.fixture / 'user-data').exists())

    def test_optional_text_rejects_incomplete_invalid_and_writable_sources(self):
        bundle = make_bundle(self.root / 'text-guard game-data')
        for args, fragment in [(['--text-source', 'ignored'], 'unknown argument'),
                               (self.text_args(**{'--text-mode': None}), 'text_mode'),
                               (self.text_args(**{'--text-mode': 'PRESENT'}), 'text_mode'),
                               (self.text_args(**{'--text-mode': ''}), 'text_mode'),
                               (self.text_args(**{'--text-package': 'absent.at1ru'}), 'text_package'),
                               (self.text_args(**{'--text-font-profile': 'arial'}), 'text_font_profile'),
                               (self.text_args(**{'--text-proportional': 'true'}), 'text_proportional'),
                               (self.text_args(**{'--text-proportional': '01'}), 'text_proportional'),
                               (self.text_args(**{'--text-proportional': '2'}), 'text_proportional'),
                               (self.text_args(**{'--text-package': 'C:relative.at1ru'}), 'drive-relative'),
                               (self.text_args(**{'--text-package': self.text_package.name + ':stream'}), 'alternate data'),
                               (self.text_args() + ['--user-data', builder.winpath(self.fixture), '--game-data', builder.winpath(bundle)], 'text_package must be outside user-data'),
                               (self.text_args() + ['--text-mode', 'observe'], 'duplicate argument')]:
            with self.subTest(args=args):
                result, payload = self.call('--dry-run', *args)
                self.assertEqual(result.returncode, 2, payload)
                self.assertIn(fragment, payload['error'])
                self.assertFalse(payload['launched'])
        font = self.fixture / 'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf'
        missing = font.with_suffix('.saved')
        font.rename(missing)
        try:
            result, payload = self.call('--dry-run', *self.text_args())
            self.assertEqual(result.returncode, 2, payload)
            self.assertIn('bundled text font', payload['error'])
        finally:
            missing.rename(font)
        self.assertFalse((self.fixture / 'user-data').exists())

    def test_font_catalog_changes_selection_and_bad_catalog_keeps_japanese(self):
        path = self.fixture / 'assets/fonts/profiles.json'
        original = path.read_bytes()
        try:
            catalog = json.loads(original)
            catalog['default_profile'] = 'pt-serif-caption'
            path.write_text(json.dumps(catalog), encoding='utf-8')
            result, payload = self.call('--dry-run', *self.text_args())
            self.assertEqual(result.returncode, 0, payload)
            self.assertEqual(payload['environment']['PS2_AT1_TEXT_FONT_PROFILE'], 'pt-serif-caption')
            self.assertEqual(payload['environment']['PS2_AT1_TEXT_FONT'],
                             builder.winpath(self.fixture / catalog['profiles'][1]['file']))
            self.assertEqual(payload['environment']['PS2_PLAYER_RU_AVAILABLE'], '1')
            for data in [b'{', None]:
                if data is None:
                    path.unlink()
                else:
                    path.write_bytes(data)
                result, payload = self.call('--dry-run')
                self.assertEqual(result.returncode, 0, payload)
                self.assertNotIn('PS2_PLAYER_RU_AVAILABLE', payload['environment'])
                self.assertNotIn('PS2_AT1_TEXT_FONT_PROFILE', payload['environment'])
                result, payload = self.call('--dry-run', '--language', 'ru-opening')
                self.assertEqual(result.returncode, 2, payload)
                self.assertIn('assets/fonts/profiles.json', payload['error'])
        finally:
            path.write_bytes(original)

    def test_optional_text_native_child_explicit_and_default_inert(self):
        text_keys = ['PS2_AT1_TEXT_' + name for name in ['PACKAGE', 'SOURCE', 'MODE', 'FONT_PROFILE', 'FONT', 'PROPORTIONAL']] + ['PS2_AT1_UI_PACKAGE']
        env = self.winenv.copy()
        env.update({key: 'inherited-must-not-enable' for key in text_keys})
        env['AT1_LOSSLESS_MUSIC'] = 'inherited-must-not-enable'
        env['WSLENV'] += ':' + ':'.join(text_keys + ['AT1_LOSSLESS_MUSIC'])
        for name, args in [('default', []), ('primary', self.text_args()),
                           ('alternative', self.text_args(**{'--text-mode': 'observe', '--text-font-profile': 'pt-serif-caption',
                                                           '--text-proportional': '0'}))]:
            with self.subTest(name=name):
                data = self.root / ('text-child-' + name)
                result, payload = self.call('--user-data', builder.winpath(data), *args, env=env)
                self.assertEqual(result.returncode, 37, payload)
                log = data / 'logs' / Path(payload['log'].replace('\\', '/')).name
                observed = json.loads(log.read_text(encoding='utf-8'))['environment']
                self.assertEqual(observed['AT1_LOSSLESS_MUSIC'], '')
                if name == 'default':
                    self.assertEqual({key: observed[key] for key in text_keys}, {key: '' for key in text_keys})
                else:
                    self.assertEqual(observed['PS2_AT1_UI_PACKAGE'], '')
                    self.assertEqual(observed['PS2_AT1_TEXT_PACKAGE'], builder.winpath(self.text_package))
                    self.assertEqual(observed['PS2_AT1_TEXT_SOURCE'], '')
                    profile, font = (('mplus-rounded-medium', 'mplusrounded1c/MPLUSRounded1c-Medium.ttf') if name == 'primary'
                                     else ('pt-serif-caption', 'ptserifcaption/PT_Serif-Caption-Web-Regular.ttf'))
                    self.assertEqual(observed['PS2_AT1_TEXT_FONT_PROFILE'], profile)
                    self.assertEqual(observed['PS2_AT1_TEXT_FONT'], builder.winpath(self.fixture / 'assets/fonts' / font))
                    self.assertEqual(observed['PS2_AT1_TEXT_MODE'], 'present' if name == 'primary' else 'observe')
                    self.assertEqual(observed['PS2_AT1_TEXT_PROPORTIONAL'], '1' if name == 'primary' else '0')
        result, payload = self.call('--dry-run', env=env)
        self.assertEqual(result.returncode, 0, payload)
        self.assertNotIn('PS2_AT1_TEXT_PACKAGE', payload['environment'])
        self.assertEqual(payload['environment']['PS2_AT1_NATIVE_BATTLE_NUMBERS'], '1')

    def test_ru_opening_cli_ini_font_and_pure_validation(self):
        config = self.root / 'external RU настройки.ini'
        config.write_text('[launcher]\nlanguage=ru-opening\n', encoding='utf-8')
        data = self.root / 'ru-pure-not-created'
        before = {p: p.read_bytes() for p in [self.bundle / 'boot.elf', self.bundle / 'disc.at1layout', self.ru_story, self.ru_ui]}
        for args in [('--language', 'ru-opening'), ('--config', builder.winpath(config)),
                     ('--language', 'ru-opening', '--text-package', builder.winpath(self.ru_story),
                      '--ui-text-package', self.ru_ui.relative_to(self.fixture).as_posix(),
                      '--text-mode', 'present', '--text-proportional', '1'),
                     ('--language', 'ru-opening', '--text-font-profile', 'pt-serif-caption')]:
            with self.subTest(args=args):
                result, payload = self.call('--dry-run', '--user-data', builder.winpath(data), *args)
                self.assertEqual(result.returncode, 0, payload)
                self.assertEqual(payload['language'], 'ru-opening')
                env = payload['environment']
                self.assertEqual(env['PS2_AT1_TEXT_PACKAGE'], builder.winpath(self.ru_story))
                self.assertEqual(env['PS2_AT1_UI_PACKAGE'], builder.winpath(self.ru_ui))
                self.assertNotIn('PS2_AT1_TEXT_SOURCE', env)
                self.assertEqual(env['PS2_AT1_TEXT_MODE'], 'present')
                self.assertEqual(env['PS2_AT1_TEXT_PROPORTIONAL'], '1')
                profile = 'pt-serif-caption' if 'pt-serif-caption' in args else 'mplus-rounded-medium'
                self.assertEqual(env['PS2_AT1_TEXT_FONT_PROFILE'], profile)
                font = ('ptserifcaption/PT_Serif-Caption-Web-Regular.ttf' if profile == 'pt-serif-caption'
                        else 'mplusrounded1c/MPLUSRounded1c-Medium.ttf')
                self.assertEqual(env['PS2_AT1_TEXT_FONT'], builder.winpath(self.fixture / 'assets/fonts' / font))
                self.assertEqual(env['PS2_NO_LIMIT'], '0')
                self.assertFalse(payload['launched'])
                result, payload = self.call('--validate', '--user-data', builder.winpath(data), *args)
                self.assertEqual(result.returncode, 0, payload)
        self.assertFalse(data.exists())
        self.assertEqual({p: p.read_bytes() for p in before}, before)

    def test_saved_system_language_drives_next_start(self):
        data = self.root / 'saved-language-user-data'
        data.mkdir()
        settings = data / 'player-settings.ini'
        args = ('--dry-run', '--user-data', builder.winpath(data))
        result, payload = self.call(*args, '--text-font-profile', 'pt-serif-caption', '--language', 'ru-opening')
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['environment']['PS2_PLAYER_RU_AVAILABLE'], '1')
        result, payload = self.call(*args)
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['environment']['PS2_PLAYER_LANGUAGE'], 'japanese')
        self.assertEqual(payload['environment']['PS2_PLAYER_RU_AVAILABLE'], '1')
        self.assertNotIn('PS2_AT1_TEXT_PACKAGE', payload['environment'])
        for language in ('ru-opening', 'japanese'):
            with self.subTest(language=language):
                settings.write_text('[launcher]\nlanguage=' + language + '\n', encoding='utf-8')
                result, payload = self.call(*args)
                self.assertEqual(result.returncode, 0, payload)
                self.assertEqual(payload['environment']['PS2_PLAYER_LANGUAGE'], language)
                self.assertEqual('PS2_AT1_TEXT_PACKAGE' in payload['environment'], language == 'ru-opening')
        backup = self.ru_ui.with_suffix('.saved')
        self.ru_ui.rename(backup)
        try:
            result, payload = self.call(*args)
            self.assertEqual(result.returncode, 0, payload)
            self.assertNotIn('PS2_PLAYER_RU_AVAILABLE', payload['environment'])
        finally:
            backup.rename(self.ru_ui)

    def test_ru_opening_editable_dialogue_file_and_explicit_selection(self):
        bundled = self.ru_story.with_suffix('.at1text')
        custom = self.root / 'Свои реплики.at1text'
        bundled.write_text('bundled test sidecar', encoding='utf-8')
        custom.write_text('custom test sidecar', encoding='utf-8')
        try:
            for extra, expected in [((), bundled), (('--text-edits', 'off'), None),
                                    (('--text-edits', builder.winpath(custom)), custom)]:
                with self.subTest(extra=extra):
                    result, payload = self.call('--dry-run', '--language', 'ru-opening', *extra)
                    self.assertEqual(result.returncode, 0, payload)
                    value = payload['environment'].get('PS2_AT1_TEXT_EDITS')
                    self.assertEqual(value, builder.winpath(expected) if expected else None)
            result, payload = self.call('--dry-run', '--language', 'ru-opening', '--text-edits', 'missing.at1text')
            self.assertEqual(result.returncode, 2, payload)
            self.assertIn('text_edits', payload['error'])
            result, payload = self.call('--dry-run', '--text-edits', builder.winpath(custom))
            self.assertEqual(result.returncode, 2, payload)
            self.assertIn('text_edits requires text_package', payload['error'])
        finally:
            bundled.unlink()
            custom.unlink()

    def test_ru_opening_conflicts_invalid_language_and_cli_precedence(self):
        for args, fragment in [(['--text-package', self.text_package.name], 'conflicts with custom text_package'),
                               (['--ui-text-package', self.ui_package.name], 'conflicts with custom ui_text_package'),
                               (['--text-mode', 'observe'], 'requires text_mode=present'),
                               (['--text-proportional', '0'], 'requires text_proportional=1'),
                               (['--text-font-profile', 'arial'], 'text_font_profile')]:
            for mode in ['--validate', '--dry-run']:
                with self.subTest(args=args, mode=mode):
                    result, payload = self.call(mode, '--language', 'ru-opening', *args)
                    self.assertEqual(result.returncode, 2, payload)
                    self.assertIn(fragment, payload['error'])
        for args in [('--language', ''), ('--language', 'ru'), ('--language', 'RU-opening'),
                     ('--language', 'japanese', '--language', 'ru-opening'), ('--language',)]:
            result, payload = self.call('--dry-run', *args)
            self.assertEqual(result.returncode, 2, payload)
        config = self.root / 'conflicting-language.ini'
        config.write_text('[launcher]\nlanguage=ru-opening\ntext_package=' + self.text_package.name + '\ntext_mode=observe\n', encoding='utf-8')
        result, payload = self.call('--dry-run', '--config', builder.winpath(config))
        self.assertEqual(result.returncode, 2, payload)
        self.assertIn('conflicts with custom', payload['error'])
        result, payload = self.call('--dry-run', '--config', builder.winpath(config), '--language', 'japanese')
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['language'], 'japanese')
        self.assertEqual(payload['environment']['PS2_AT1_TEXT_PACKAGE'], builder.winpath(self.text_package))
        self.assertEqual(payload['environment']['PS2_AT1_TEXT_MODE'], 'observe')
        self.assertNotIn('PS2_AT1_UI_PACKAGE', payload['environment'])
        self.assertFalse((self.fixture / 'user-data').exists())

    def test_ru_opening_missing_bundled_packages_and_japanese_inert(self):
        for target, fragment in [(self.ru_story, 'text_package'), (self.ru_ui, 'ui_text_package')]:
            saved = target.with_suffix('.saved')
            target.rename(saved)
            try:
                for mode in ['--validate', '--dry-run']:
                    result, payload = self.call(mode, '--language', 'ru-opening')
                    self.assertEqual(result.returncode, 2, payload)
                    self.assertIn(fragment, payload['error'])
                result, payload = self.call('--dry-run')
                self.assertEqual(result.returncode, 0, payload)
                self.assertEqual(payload['language'], 'japanese')
                self.assertNotIn('PS2_AT1_TEXT_PACKAGE', payload['environment'])
                self.assertEqual(payload['environment']['PS2_AT1_NATIVE_BATTLE_NUMBERS'], '1')
            finally:
                saved.rename(target)
        self.assertFalse((self.fixture / 'user-data').exists())

    def test_native_labels_locale_optional_and_path_guards(self):
        bundled = self.ru_ui.parent / 'menu.at1labels'
        custom = self.fixture / 'caption русский.at1labels'
        key = 'PS2_AT1_NATIVE_LABELS'
        args = ['--dry-run', '--language', 'ru-opening']
        self.assertFalse(bundled.exists())
        result, payload = self.call(*args)
        self.assertEqual(result.returncode, 0, payload)
        self.assertNotIn(key, payload['environment'])
        bundled.write_bytes(b'catalog format is validated by the runtime, not launcher')
        custom.write_bytes(b'custom caption catalog')
        try:
            config = self.root / 'native-labels.ini'
            config.write_text('[launcher]\nlanguage=ru-opening\nnative_labels_package=' + custom.name + '\n', encoding='utf-8')
            for extra, expected in [([], bundled), (['--native-labels-package', custom.name], custom)]:
                result, payload = self.call(*args, *extra)
                self.assertEqual(result.returncode, 0, payload)
                self.assertEqual(payload['environment'][key], builder.winpath(expected))
            result, payload = self.call('--dry-run', '--config', builder.winpath(config))
            self.assertEqual(result.returncode, 0, payload)
            self.assertEqual(payload['environment'][key], builder.winpath(custom))
            for language in ['japanese']:
                result, payload = self.call('--dry-run', '--language', language)
                self.assertEqual(result.returncode, 0, payload)
                self.assertNotIn(key, payload['environment'])
                result, payload = self.call('--dry-run', '--language', language,
                                            '--native-labels-package', custom.name)
                self.assertEqual(result.returncode, 2, payload)
                self.assertIn('requires language=ru-opening', payload['error'])
            data = self.root / 'caption-private-data'
            data.mkdir()
            writable = data / 'menu.at1labels'
            writable.write_bytes(b'not a permitted catalog location')
            for extra, fragment in [(['--native-labels-package', 'missing.at1labels'], 'existing accessible file'),
                                    (['--native-labels-package', 'C:relative.at1labels'], 'drive-relative'),
                                    (['--native-labels-package', builder.winpath(writable), '--user-data', builder.winpath(data)], 'outside user-data')]:
                result, payload = self.call(*args, *extra)
                self.assertEqual(result.returncode, 2, payload)
                self.assertIn(fragment, payload['error'])
            bundled.unlink()
            os.symlink(custom, bundled)
            result, payload = self.call(*args)
            self.assertEqual(result.returncode, 2, payload)
            self.assertIn('symlinks/junctions', payload['error'])
        finally:
            bundled.unlink(missing_ok=True)
            custom.unlink(missing_ok=True)

    def test_native_labels_actual_child_locale_and_inherited_isolation(self):
        bundled = self.ru_ui.parent / 'menu.at1labels'
        key = 'PS2_AT1_NATIVE_LABELS'
        env = self.winenv.copy()
        env[key] = 'inherited-must-not-enable'
        env['WSLENV'] += ':' + key
        bundled.write_bytes(b'synthetic catalog; child only records environment')
        try:
            for language in ['japanese', 'ru-opening']:
                data = self.root / ('native-label-child-' + language)
                result, payload = self.call('--language', language,
                                            '--user-data', builder.winpath(data), env=env)
                self.assertEqual(result.returncode, 37, payload)
                log = data / 'logs' / Path(payload['log'].replace('\\', '/')).name
                observed = json.loads(log.read_text(encoding='utf-8'))['environment']
                self.assertEqual(observed[key], builder.winpath(bundled) if language == 'ru-opening' else '')
        finally:
            bundled.unlink(missing_ok=True)

    def test_native_battle_caption_cli_ini_prerequisites(self):
        bundled = self.ru_ui.parent / 'menu.at1labels'
        keys = ['PS2_AT1_NATIVE_BATTLE_NAMES', 'PS2_AT1_NATIVE_BATTLE_COMMANDS']
        args = ['--dry-run', '--language', 'ru-opening']
        self.assertFalse(bundled.exists())
        for option in ['--native-battle-names', '--native-battle-commands']:
            result, payload = self.call(*args, option, '1')
            self.assertEqual(result.returncode, 2, payload)
            self.assertIn('requires an existing native caption catalog', payload['error'])
        bundled.write_bytes(b'catalog validated by runtime, not launcher')
        try:
            result, payload = self.call(*args)
            self.assertEqual(result.returncode, 0, payload)
            for key in keys: self.assertNotIn(key, payload['environment'])
            for i, option in enumerate(['--native-battle-names', '--native-battle-commands']):
                result, payload = self.call(*args, option, '1')
                self.assertEqual(result.returncode, 0, payload)
                self.assertEqual(payload['environment'][keys[i]], '1')
                self.assertNotIn(keys[1-i], payload['environment'])
                for value in ['2', '-1', 'yes', '']:
                    result, payload = self.call(*args, option, value)
                    self.assertEqual(result.returncode, 2, payload)
                for language in ['japanese']:
                    result, payload = self.call('--dry-run', '--language', language, option, '1')
                    self.assertEqual(result.returncode, 2, payload)
                    self.assertIn('requires language=ru-opening', payload['error'])
            config = self.root / 'battle-caption.ini'
            config.write_text('[launcher]\nlanguage=ru-opening\nnative_battle_names=1\nnative_battle_commands=1\n', encoding='utf-8')
            result, payload = self.call('--dry-run', '--config', builder.winpath(config))
            self.assertEqual(result.returncode, 0, payload)
            for key in keys: self.assertEqual(payload['environment'][key], '1')
            result, payload = self.call('--dry-run', '--config', builder.winpath(config), '--native-battle-names', '0', '--native-battle-commands', '0')
            self.assertEqual(result.returncode, 0, payload)
            for key in keys: self.assertNotIn(key, payload['environment'])
        finally:
            bundled.unlink(missing_ok=True)

    def test_editable_battle_table_launch_plan(self):
        directory = self.ru_story.parent
        table, label_catalog = directory / 'battle.at1text', directory / 'menu.at1labels'
        label_catalog.write_bytes(b'synthetic caption catalog')
        table.write_bytes('AT1BATTLE1\nbattle.command.attack\tУдар\nbattle.name.lyner\tЛайнёр\n'.encode())
        custom = self.root / 'Новые подписи.at1text'
        custom.write_bytes('\ufeffAT1BATTLE1\r\nheading.commands\tВарианты\r\nstat.mp\tМП\r\n'.encode())
        try:
            args = ['--dry-run', '--language', 'ru-opening']
            result, payload = self.call(*args)
            self.assertEqual(result.returncode, 0, payload)
            self.assertEqual(payload['environment']['PS2_AT1_BATTLE_TEXT'], builder.winpath(table))
            self.assertEqual(payload['environment']['PS2_AT1_NATIVE_BATTLE_NAMES'], '1')
            self.assertEqual(payload['environment']['PS2_AT1_NATIVE_BATTLE_COMMANDS'], '1')
            self.assertNotIn('PS2_AT1_NATIVE_BATTLE_HEADINGS', payload['environment'])
            result, payload = self.call(*args, '--battle-text', builder.winpath(custom), '--native-battle-names', '0')
            self.assertEqual(result.returncode, 0, payload)
            self.assertEqual(payload['environment']['PS2_AT1_BATTLE_TEXT'], builder.winpath(custom))
            self.assertNotIn('PS2_AT1_NATIVE_BATTLE_NAMES', payload['environment'])
            self.assertEqual(payload['environment']['PS2_AT1_NATIVE_BATTLE_HEADINGS'], '1')
            self.assertEqual(payload['environment']['PS2_AT1_NATIVE_BATTLE_STATS'], '1')
            result, payload = self.call(*args, '--battle-text', 'off')
            self.assertEqual(result.returncode, 0, payload)
            self.assertNotIn('PS2_AT1_BATTLE_TEXT', payload['environment'])
            self.assertNotIn('PS2_AT1_NATIVE_BATTLE_COMMANDS', payload['environment'])
            table.write_bytes(b'AT1BATTLE1\nbattle.command.unknown\tInvalid\n')
            result, payload = self.call(*args)
            self.assertEqual(result.returncode, 2, payload)
            self.assertIn('battle text line 2', payload['error'])
            result, payload = self.call('--dry-run', '--language', 'japanese')
            self.assertEqual(result.returncode, 0, payload)
            self.assertNotIn('PS2_AT1_BATTLE_TEXT', payload['environment'])
        finally:
            custom.unlink()
            table.unlink()
            label_catalog.unlink()

    def test_native_battle_caption_actual_child_inherited_isolation(self):
        bundled = self.ru_ui.parent / 'menu.at1labels'
        keys = ['PS2_AT1_NATIVE_BATTLE_NAMES', 'PS2_AT1_NATIVE_BATTLE_COMMANDS']
        env = self.winenv.copy()
        for key in keys:
            env[key] = '1'
            env['WSLENV'] += ':' + key
        bundled.write_bytes(b'catalog; fake child records environment')
        try:
            for mode in ['default', 'explicit', 'disabled']:
                data = self.root / ('battle-caption-child-' + mode)
                extra = [] if mode == 'default' else ['--native-battle-names', '1' if mode == 'explicit' else '0', '--native-battle-commands', '1' if mode == 'explicit' else '0']
                result, payload = self.call('--language', 'ru-opening', '--user-data', builder.winpath(data), *extra, env=env)
                self.assertEqual(result.returncode, 37, payload)
                log = data / 'logs' / Path(payload['log'].replace('\\', '/')).name
                observed = json.loads(log.read_text(encoding='utf-8'))['environment']
                for key in keys: self.assertEqual(observed[key], '1' if mode == 'explicit' else '')
        finally:
            bundled.unlink(missing_ok=True)

    def test_optional_ui_package_and_component_source_advanced_cli_ini(self):
        config = self.root / 'advanced-ui.ini'
        config.write_text('[launcher]\ntext_package=' + self.text_package.name + '\nui_text_package=' + self.ui_package.name +
                          '\ntext_mode=observe\n', encoding='utf-8')
        for args in [self.text_args() + ['--ui-text-package', self.ui_package.name],
                     ['--config', builder.winpath(config)]]:
            result, payload = self.call('--dry-run', *args)
            self.assertEqual(result.returncode, 0, payload)
            self.assertEqual(payload['environment']['PS2_AT1_UI_PACKAGE'], builder.winpath(self.ui_package))
            self.assertNotIn('PS2_AT1_TEXT_SOURCE', payload['environment'])
        ui_data = self.root / 'ui-writable-boundary'
        ui_data.mkdir()
        writable_ui = ui_data / 'ui.at1ui'
        writable_ui.write_bytes(self.ui_package.read_bytes())
        for args, fragment in [(['--ui-text-package', self.ui_package.name], 'requires text_package'),
                               (self.text_args() + ['--ui-text-package', 'missing.at1ui'], 'ui_text_package'),
                               (self.text_args() + ['--ui-text-package', 'C:relative.at1ui'], 'drive-relative'),
                               (self.text_args() + ['--ui-text-package', '\\root-relative.at1ui'], 'root-relative'),
                               (self.text_args() + ['--ui-text-package', self.ui_package.name + ':stream'], 'alternate data'),
                               (self.text_args() + ['--ui-text-package', builder.winpath(writable_ui), '--user-data', builder.winpath(ui_data)], 'ui_text_package must be outside user-data')]:
            result, payload = self.call('--dry-run', *args)
            self.assertEqual(result.returncode, 2, payload)
            self.assertIn(fragment, payload['error'])

    def test_text_package_reparse_guards(self):
        # Test both leaf links and a bundled directory link. Never consume a
        # linked translation/source/font outside the distribution's path guard.
        for target, args in [(self.ru_story, ['--language', 'ru-opening']),
                             (self.ru_ui, ['--language', 'ru-opening']),
                             (self.ru_story.parent, ['--language', 'ru-opening']),
                             (self.fixture / 'assets/fonts/profiles.json', ['--language', 'ru-opening']),
                             (self.fixture / 'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf', ['--language', 'ru-opening'])]:
            with self.subTest(target=target):
                saved = target.with_name(target.name + '.saved')
                target.rename(saved)
                os.symlink(saved, target, target_is_directory=saved.is_dir())
                try:
                    result, payload = self.call('--dry-run', *args)
                    self.assertEqual(result.returncode, 2, payload)
                    self.assertIn('symlinks/junctions', payload['error'])
                finally:
                    target.unlink()
                    saved.rename(target)
        self.assertFalse((self.fixture / 'user-data').exists())

    def test_ru_opening_fake_child_environment_and_relocation(self):
        relocated = self.root / 'RU relocated пробел 空'
        shutil.copytree(self.fixture, relocated)
        # Remove old packages while the relocated entrypoint runs: borrowing the
        # original distribution's packages would fail, not pass by coincidence.
        original = self.ru_story.parent
        hidden = original.with_name('ru-opening.saved')
        original.rename(hidden)
        try:
            data = relocated / 'ru user data'
            env = self.winenv.copy()
            hostile = {'PS2_AT1_UI_PACKAGE': 'unowned-ui', 'PS2_AT1_TEXT_SOURCE': 'unowned-source',
                       'PS2_AT1_TEXT_PACKAGE': 'unowned-story', 'PS2_AT1_TEXT_MODE': 'observe',
                       'PS2_AT1_TEXT_PROPORTIONAL': '0'}
            env.update(hostile)
            env['WSLENV'] += ':' + ':'.join(hostile)
            result, payload = native_json(relocated / self.exe.name, '--language', 'ru-opening',
                                          '--user-data', data.name, env=env, cwd=self.root)
            self.assertEqual(result.returncode, 37, payload)
            log = data / 'logs' / Path(payload['log'].replace('\\', '/')).name
            observed = json.loads(log.read_text(encoding='utf-8'))
            child_env = observed['environment']
            self.assertEqual(observed['cwd'], builder.winpath(data))
            self.assertEqual(child_env['PS2_AT1_TEXT_PACKAGE'], builder.winpath(relocated / 'localization/ru-opening/opening.at1ru'))
            self.assertEqual(child_env['PS2_AT1_UI_PACKAGE'], builder.winpath(relocated / 'localization/ru-opening/basic-ui.at1ui'))
            self.assertEqual(child_env['PS2_AT1_TEXT_SOURCE'], '')
            self.assertEqual(child_env['PS2_AT1_TEXT_MODE'], 'present')
            self.assertEqual(child_env['PS2_AT1_TEXT_PROPORTIONAL'], '1')
            self.assertEqual(child_env['PS2_AT1_TEXT_FONT_PROFILE'], 'mplus-rounded-medium')
            self.assertEqual(child_env['PS2_AT1_TEXT_FONT'], builder.winpath(relocated / 'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf'))
            self.assertEqual(child_env['PS2_NO_LIMIT'], '0')
            self.assertTrue((data / 'callback-marker.txt').is_file())
            self.assertFalse((self.fixture / data.name).exists())
        finally:
            hidden.rename(original)

    def test_nested_reparse_refusal_before_mutation(self):
        outside = self.root / 'protected outside'
        outside.mkdir()
        sentinel = outside / 'sentinel.txt'
        sentinel.write_bytes(b'must not be touched')
        for name in ['data', 'card.ps2', 'logs', 'tmp']:
            data = self.root / ('guard-' + name.replace('.', '-'))
            if name == 'data':
                os.symlink(outside, data, target_is_directory=True)
                link = data
            else:
                data.mkdir()
                link = data / name
                os.symlink(outside, link, target_is_directory=True)
            try:
                result, payload = self.call('--user-data', builder.winpath(data.parent) + '\\' + data.name)
                self.assertEqual(result.returncode, 2, payload)
                self.assertIn('symlinks/junctions', payload['error'])
                self.assertFalse(payload['launched'])
                self.assertEqual(list(outside.iterdir()), [sentinel])
                self.assertEqual(sentinel.read_bytes(), b'must not be touched')
            finally:
                link.unlink()

    def test_native_display_render_handoff(self):
        data = self.root / 'display contract'; data.mkdir()
        saved = data / 'player-settings.ini'
        args = ('--dry-run', '--user-data', builder.winpath(data))
        for case, language in [('desktop-fhd', 'japanese'), ('desktop-4k', 'ru-opening')]:
            result, plan = self.call(*args, '--profile', case, '--language', language)
            self.assertEqual(result.returncode, 0, plan)
            self.assertEqual(plan['environment']['PS2_RENDER_PERCENT'], '100')
            self.assertNotIn('PS2_SCALE', plan['environment'])
            self.assertIn('--widescreen', plan['argv'])
        saved.write_text('[launcher]\nprofile=custom\nwidth=1600\nheight=900\nrender_percent=125\nwidescreen=1\n', encoding='utf-8')
        original = saved.read_bytes()
        result, plan = self.call(*args)
        self.assertEqual(result.returncode, 0, plan)
        self.assertIn('--widescreen', plan['argv'])
        self.assertEqual(plan['environment']['PS2_RENDER_PERCENT'], '125')
        self.assertNotIn('PS2_SCALE', plan['environment'])
        for percent in ('50','75','100','125','150','200'):
            result, plan = self.call(*args, '--render-percent', percent, '--widescreen', '0')
            self.assertEqual(result.returncode, 0, plan)
            self.assertEqual(plan['environment']['PS2_RENDER_PERCENT'], percent)
            self.assertEqual((plan['environment']['PS2_WINDOW_WIDTH'],plan['environment']['PS2_WINDOW_HEIGHT']), ('1600','900'))
            self.assertNotIn('PS2_SCALE', plan['environment'])
            self.assertNotIn('--widescreen', plan['argv'])
        self.assertEqual(saved.read_bytes(), original)
        for invalid in [('--render-percent','99'), ('--render-percent','050')]:
            result, plan = self.call(*args, *invalid)
            self.assertEqual(result.returncode, 2, plan)
            self.assertIn('render_percent', plan['error'])

    def test_profiles_ini_hd_and_no_windows_dry_run(self):
        textures = self.root / 'SLUS-21445/replacements'
        textures.mkdir(parents=True, exist_ok=True)
        for profile, expected in [('steam-deck', ('1280', '800', '100', '1')),
                                  ('desktop-fhd', ('1920', '1080', '100', '0')),
                                  ('desktop-qhd', ('2560', '1440', '100', '0')),
                                  ('desktop-4k', ('3840', '2160', '100', '0'))]:
            with self.subTest(profile=profile):
                result, payload = self.call('--dry-run', '--profile', profile, '--textures', builder.winpath(textures))
                self.assertEqual(result.returncode, 0, payload)
                env = payload['environment']
                self.assertEqual(tuple(env[x] for x in ['PS2_WINDOW_WIDTH', 'PS2_WINDOW_HEIGHT', 'PS2_RENDER_PERCENT', 'PS2_FULLSCREEN']), expected)
                self.assertEqual(env['PS2_NATIVE_TEXTURES'], builder.winpath(textures))
                self.assertIn('--widescreen', payload['argv'])
                self.assertNotIn('--elf', payload['argv'])
                self.assertFalse((self.fixture / 'user-data').exists())
        config = self.root / 'профиль.ini'
        config.write_text('\ufeff[launcher]\nprofile=custom\nwidth=1600\nheight=900\nrender_percent=150\n', encoding='utf-8')
        result, payload = native_json(self.exe, '--dry-run', '--config', builder.winpath(config), env=self.winenv)
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(payload['environment']['PS2_WINDOW_WIDTH'], '1600')
        result, payload = self.call('--dry-run', '--profile', 'custom', '--width', '1600', '--height', '900', '--render-percent', '99')
        self.assertEqual(result.returncode, 2)
        self.assertIn('render_percent', payload['error'])

    def test_missing_input_payload_paths_and_overflow_no_windows(self):
        result, payload = native_json(self.exe, '--validate', '--game-data', 'absent directory', env=self.winenv)
        self.assertEqual(result.returncode, 2)
        self.assertIn('game-data must be an existing directory', payload['error'])
        result, payload = self.call('--dry-run', '--user-data', 'a' * 241)
        self.assertEqual(result.returncode, 2)
        self.assertIn('path overflow', payload['error'])
        for value, message in [('C:relative-dir', 'drive-relative'), ('C:\\dir:stream', 'alternate data')]:
            result, payload = native_json(self.exe, '--validate', '--game-data', value, env=self.winenv)
            self.assertEqual(result.returncode, 2)
            self.assertIn(message, payload['error'])
        # Same synthetic source validates even with no game payload; dry-run must refuse it.
        isolated = self.root / 'without payload'
        isolated.mkdir(exist_ok=True)
        shutil.copy2(self.exe, isolated / 'diagnostic.exe')
        source = ('--game-data', builder.winpath(self.bundle))
        result, payload = native_json(isolated / 'diagnostic.exe', '--validate', *source, env=self.winenv)
        self.assertEqual(result.returncode, 0, payload)
        result, payload = native_json(isolated / 'diagnostic.exe', '--dry-run', *source, env=self.winenv)
        self.assertEqual(result.returncode, 2)
        self.assertIn('payload missing', payload['error'])
        self.assertFalse((isolated / 'user-data').exists())
        result, payload = self.call('--dry-run', '--user-data', builder.winpath(self.fixture))
        self.assertEqual(result.returncode, 2)
        self.assertIn('game-data and user-data must not overlap', payload['error'])

    def test_windows_argv_quoting_edge_cases(self):
        result = run([self.exe, '--quote-self-test'], env=self.winenv)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('quoting PASS', result.stdout)

    def test_embedded_callback_environment_cwd_exit_and_relocation(self):
        relocated = self.root / 'relocated пробел 日本'
        shutil.copytree(self.fixture, relocated)
        data = relocated / 'own data данные'
        env = self.winenv.copy()
        hostile = {'PS2_NO_LIMIT': '1', 'PS2_VU_CXX': 'C:\\unbundled-sdk\\clang++.exe', 'PS2_PAD_SCRIPT': 'fake',
                   'PS2_PC_DEFAULT_CARD': '1',
                   'PS2_EE_LIVE': 'sdk-enabled', 'PS2_GS_BACKEND': 'wrong', 'SDL_AUDIODRIVER': 'dummy',
                   'PS2_PCSX2_GS_SNAPSHOT': 'C:\\unowned.ppm', 'PS2_WINDOW_TITLE': 'hostile', 'DOD_TEST': '1', 'SDL_VIDEODRIVER': 'dummy',
                   'SteamAppId': 'synthetic-boundary-only', 'SDL_GAMECONTROLLERCONFIG': 'synthetic-preserve'}
        env.update(hostile)
        env['WSLENV'] += ':' + ':'.join(hostile)
        result, payload = native_json(relocated / self.exe.name,
            '--user-data', 'own data данные', '--profile', 'steam-deck', env=env, cwd=self.root)
        self.assertEqual(result.returncode, 37, payload)
        self.assertEqual(payload['child_exit_code'], 37)
        log = data / 'logs' / Path(payload['log'].replace('\\', '/')).name
        observed = json.loads(log.read_text(encoding='utf-8'))
        self.assertEqual(observed['cwd'], builder.winpath(data))
        self.assertEqual(observed['argv'], [builder.winpath(relocated / 'ArTonelico.exe'), builder.winpath(relocated / 'game-data/boot.elf'),
            '--disc', builder.winpath(relocated / 'game-data/disc.at1layout'),
            '--window', '--memcard', builder.winpath(data / 'card.ps2'), '--game-dir', builder.winpath(data), '--no-record', '--widescreen'])
        child_env = observed['environment']
        self.assertEqual(child_env['PS2_EE_LIVE'], '0')
        self.assertEqual(child_env['PS2_VU_LIVE'], '0')
        self.assertEqual(child_env['PS2_GS_BACKEND'], '')
        self.assertEqual(child_env['PS2_PCSX2_GS_DLL'], '')
        self.assertEqual(child_env['PS2_PCSX2_GS_CACHE'], '')
        self.assertEqual(child_env['TEMP'], builder.winpath(data / 'tmp'))
        self.assertEqual(child_env['PS2_NO_LIMIT'], '0')
        self.assertEqual(child_env['PS2_PC_DEFAULT_CARD'], '1')
        for key in ('PS2_VU_CXX', 'PS2_PAD_SCRIPT', 'PS2_PCSX2_GS_SNAPSHOT', 'DOD_TEST', 'SDL_AUDIODRIVER', 'SDL_VIDEODRIVER'):
            self.assertEqual(child_env[key], '')
        self.assertEqual(child_env['PS2_WINDOW_TITLE'], 'Ar tonelico')
        self.assertEqual(child_env['SteamAppId'], hostile['SteamAppId'])
        self.assertEqual(child_env['SDL_GAMECONTROLLERCONFIG'], hostile['SDL_GAMECONTROLLERCONFIG'])
        self.assertTrue((data / 'callback-marker.txt').is_file())
        self.assertFalse((self.fixture / 'own data данные').exists())
        # No writes outside explicitly selected data in relocated payload.
        self.assertEqual({p.relative_to(relocated).as_posix() for p in relocated.rglob('*') if p.is_file() and p.parts[-1] == 'callback-marker.txt'}, {'own data данные/callback-marker.txt'})

    def test_real_component_source_readonly_guard_once(self):
        real_game_data = getattr(OPTIONS, 'real_game_data', None)
        if real_game_data is None:
            self.skipTest('--real-game-data not supplied')
        source = real_game_data.resolve(strict=True)
        paths = [source / 'boot.elf', source / 'disc.at1layout']
        def stat():
            return [(s.st_size, s.st_mtime_ns, s.st_mode) for s in (p.stat() for p in paths)]
        before = stat()
        result, payload = self.call('--validate', '--game-data', builder.winpath(source), production=True)
        self.assertEqual(result.returncode, 0, payload)
        self.assertEqual(stat(), before)
        self.assertEqual(payload['elf_sha256'], EXPECTED_ELF)
        self.assertEqual(payload['bytes_read'], paths[0].stat().st_size)
        self.assertFalse(payload['launched'])
        RESULTS.append({'real_component_data_readonly': {'result': payload, 'size_mtime_mode_unchanged': True}})

        # Same accepted header and size, changed final byte (>9 MiB from the
        # prefix). The production launcher must hash through the last chunk.
        tampered = self.root / 'boot-tail-changed'
        tampered.mkdir()
        shutil.copyfile(paths[0], tampered / 'boot.elf')
        shutil.copyfile(paths[1], tampered / 'disc.at1layout')
        with (tampered / 'boot.elf').open('r+b') as boot:
            boot.seek(-1, os.SEEK_END)
            last = boot.read(1)
            boot.seek(-1, os.SEEK_END)
            boot.write(bytes([last[0] ^ 1]))
        out = self.root / 'boot-tail-no-writes'
        result, payload = self.call('--dry-run', '--game-data', builder.winpath(tampered),
                                    '--user-data', builder.winpath(out), production=True)
        self.assertEqual(result.returncode, 2, payload)
        self.assertIn('source-mismatch', payload['error'])
        self.assertFalse(out.exists())


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--player', type=Path, help='optional production player used for read-only source rejection')
    parser.add_argument('--real-game-data', type=Path)
    parser.add_argument('--cxx', type=Path, default=builder.DEFAULT_CXX)
    parser.add_argument('--case', action='append', help='exact LauncherTests method; repeat to run only affected cases')
    OPTIONS, rest = parser.parse_known_args()
    suite = (unittest.TestSuite(LauncherTests(name) for name in OPTIONS.case) if OPTIONS.case
             else unittest.defaultTestLoader.loadTestsFromTestCase(LauncherTests))
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    receipt = {'schema': 1, 'tests_run': result.testsRun, 'failures': len(result.failures), 'errors': len(result.errors),
               'skipped': len(result.skipped), 'player': {'path': str(OPTIONS.player), 'sha256': builder.digest(OPTIONS.player)} if OPTIONS.player else {'private_production_fixture': True},
               'source_files': {name: builder.digest(PROJECT / name) for name in [*SOURCE_BINDINGS, 'tests/test_port_launcher.py']},
               'evidence': RESULTS, 'game_launched': False, 'windows_created': False,
               'deck_proton_tested': False}
    if os.environ.get('AGENT_OUT_DIR'):
        (Path(os.environ['AGENT_OUT_DIR']) / 'launcher-tests.json').write_text(json.dumps(receipt, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    sys.exit(not result.wasSuccessful())
