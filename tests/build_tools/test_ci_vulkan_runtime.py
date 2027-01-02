"""Behavioral checks for the relocated Vulkan CI runtime and its API gate."""
import shlex
import subprocess
import shutil
import sys
import json
import os
from pathlib import Path
import tempfile
import textwrap
import unittest


ROOT = Path(__file__).resolve().parents[2]
CLI = ROOT / 'tools/ci_vulkan_runtime.py'


class VulkanArchiveTests(unittest.TestCase):
    def test_player_renderer_budget_and_failure(self):
        import threading
        from unittest.mock import patch

        caller = threading.get_ident()
        started = threading.Event()
        release = threading.Event()

        def compile_archive(*, target, jobs):
            self.assertEqual(target, build_vulkan.WINDOWS_TARGET)
            if threading.get_ident() == caller:
                self.assertEqual(jobs, 1)
                return Path('archive.a')
            self.assertEqual(jobs, 3)
            started.set()
            self.assertTrue(release.wait(10))
            raise RuntimeError('renderer failed')

        with patch.object(sys, 'path', [str(ROOT / 'tools'), *sys.path]):
            import build_vulkan
            with patch.object(build_vulkan, 'build', compile_archive):
                with build_vulkan.prepare_player(jobs=1) as finish:
                    self.assertEqual(finish()[0], Path('archive.a'))
                with build_vulkan.prepare_player(jobs=4) as finish:
                    self.assertTrue(started.wait(10))
                    release.set()
                    with self.assertRaisesRegex(RuntimeError, 'renderer failed'):
                        finish()

    def test_windows_sdk_selects_relocated_host_tools_and_respects_overrides(self):
        from unittest.mock import patch

        with tempfile.TemporaryDirectory() as work, patch.object(sys, 'path', [str(ROOT / 'tools'), *sys.path]):
            import build_vulkan
            sdk = Path(work) / 'shared tools'
            rust = sdk / 'at1-rust-1.97.1'
            shaders = sdk / 'at1-offline-shader-tools'
            linker = sdk / 'llvm/bin/clang++.exe'
            env = {'PATH': 'existing'}
            build_vulkan.windows_sdk_env(env, sdk, linker, None)
            self.assertEqual(env, {'PATH': 'existing'})
            for path in (rust / 'bin/cargo.exe', rust / 'bin/rustc.exe', rust / 'libclang/libclang.dll',
                         shaders / 'glslangValidator.exe', shaders / 'spirv-val.exe'):
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
            build_vulkan.windows_sdk_env(env, sdk, linker, None)
            self.assertEqual(env['CARGO'], str(rust / 'bin/cargo.exe'))
            self.assertEqual(env['RUSTC'], str(rust / 'bin/rustc.exe'))
            self.assertEqual(env['CARGO_HOME'], str(rust / 'cargo'))
            self.assertEqual(env['LIBCLANG_PATH'], str(rust / 'libclang'))
            self.assertEqual(env['AT1_GLSLANG'], str(shaders / 'glslangValidator.exe'))
            self.assertEqual(env['AT1_SPIRV_VAL'], str(shaders / 'spirv-val.exe'))
            self.assertIn(str(linker.parent), env['PATH'].split(os.pathsep))
            mingw = rust / 'lib/rustlib/x86_64-pc-windows-gnu/lib/self-contained/libgcc.a'
            mingw.parent.mkdir(parents=True)
            mingw.touch()
            env = {'PATH': 'existing', 'LIBRARY_PATH': 'custom'}
            build_vulkan.windows_sdk_env(env, sdk, linker, None)
            self.assertIn(str(linker.parent), env['PATH'].split(os.pathsep))
            self.assertEqual(env['LIBRARY_PATH'].split(os.pathsep), ['custom', str(mingw.parent)])
            overrides = {'CARGO': 'my-cargo', 'LIBCLANG_PATH': 'custom', 'VULKAN_SDK': 'custom'}
            env = overrides.copy()
            build_vulkan.windows_sdk_env(env, sdk, linker, None)
            self.assertEqual(env, overrides)

    def test_windows_bindgen_uses_gnu_abi_and_flat_mingw_headers(self):
        from unittest.mock import patch

        with tempfile.TemporaryDirectory() as work, patch.object(sys, 'path', [str(ROOT / 'tools'), *sys.path]):
            import build_vulkan
            root = Path(work).resolve()
            include = root / 'SDK with spaces/include'
            include.mkdir(parents=True)
            for name in ('stdint.h', 'crtdefs.h'):
                (include / name).touch()
            crate = root / 'upstream/runtime/core/engine/vulkan'
            crate.mkdir(parents=True)
            (crate / 'Cargo.lock').touch()
            (crate / 'Cargo.toml').touch()
            target = build_vulkan.WINDOWS_TARGET
            with patch.dict(os.environ, BINDGEN_EXTRA_CLANG_ARGS=''), \
                    patch.object(subprocess, 'run', side_effect=InterruptedError) as run:
                with self.assertRaises(InterruptedError):
                    build_vulkan.build(project=root, target=target, target_dir=root / 'cache',
                                       linker=include.parent / 'bin/clang++.exe')
            command = run.call_args.args[0]
            manifest = Path(command[command.index('--manifest-path') + 1])
            target_dir = Path(command[command.index('--target-dir') + 1])
            self.assertFalse(manifest.is_relative_to(target_dir))
            args = shlex.split(run.call_args.kwargs['env']['BINDGEN_EXTRA_CLANG_ARGS'])
            self.assertIn('--target=' + target, args)
            self.assertEqual(args[args.index('-isystem') + 1], include.as_posix())

    def test_only_player_needs_a_cache_snapshot(self):
        from unittest.mock import patch

        with tempfile.TemporaryDirectory() as work, patch.object(sys, 'path', [str(ROOT / 'tools'), *sys.path]):
            import build_vulkan
            root = Path(work)
            crate = root / 'upstream/runtime/core/engine/vulkan'
            (crate / 'include').mkdir(parents=True)
            (crate / 'include/vulkan.h').write_bytes(b'header')
            (crate / 'Cargo.lock').write_bytes(b'lock')
            (crate / 'Cargo.toml').touch()
            cache, sdk = root / 'cache', root / 'sdk'
            release = cache / 'cargo/release'
            release.mkdir(parents=True)
            archive = release / 'libat1_vulkan.a'
            shared = release / 'libat1_vulkan.so'
            archive.write_bytes(b'fixture')
            shared.write_bytes(b'shared')
            manifest = cache / 'crate-source' / crate.relative_to(root) / 'Cargo.toml'
            message = {'reason': 'compiler-artifact', 'manifest_path': str(manifest),
                       'filenames': [str(archive), str(shared)]}
            with patch.object(subprocess, 'run') as cargo:
                cargo.return_value.stdout = json.dumps(message).encode()
                result = build_vulkan.build(project=root, target_dir=cache, sdk=sdk)
                self.assertEqual(cargo.call_args.args[0][1:4], ['build', '--features', 'shader-fixtures'])
                self.assertEqual(result, sdk / 'lib' / archive.name)
                self.assertFalse((cache / 'artifacts').exists())
                archive.write_bytes(b'player')
                snapshot = build_vulkan.build(project=root, target_dir=cache)
                archive.write_bytes(b'next build')
            self.assertEqual(snapshot.read_bytes(), b'player')
            self.assertEqual(result.read_bytes(), b'fixture')
            receipt = json.loads((sdk / 'build-receipt.json').read_text())
            build_vulkan.fixture_library_digest(sdk, shared.name, receipt)
            local = root / 'cmake' / archive.name
            with patch.object(build_vulkan, 'build', return_value=snapshot), \
                    patch.object(sys, 'argv', ['build_vulkan.py', '--copy-to', str(local)]):
                build_vulkan.main()
            self.assertEqual(local.read_bytes(), b'player')
            local.write_bytes(b'local graph changed')
            self.assertEqual(snapshot.read_bytes(), b'player')


class VulkanRuntimeTests(unittest.TestCase):
    def setUp(self):
        if not shutil.which('gcc') or not sys.platform.startswith('linux'):
            self.skipTest('requires the Linux Vulkan runtime target and gcc')
        triple = subprocess.check_output(['gcc', '-print-multiarch'], text=True).strip()
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name) / 'packages'
        self.runtime = Path(temporary.name) / 'runtime'
        self.libdir = self.root / 'usr/lib' / triple
        for name in ('libvulkan.so.1', 'libvulkan_lvp.so', 'libVkLayer_khronos_validation.so', 'libX11.so'):
            self.write(self.libdir / name, 'fixture')
        self.write(self.root / 'usr/include/X11/Xlib.h', 'fixture')
        self.write(self.root / 'usr/share/vulkan/explicit_layer.d/VkLayer_khronos_validation.json',
                   json.dumps({'layer': {'library_path': f'/usr/lib/{triple}/libVkLayer_khronos_validation.so'}}))
        for name in ('Xvfb', 'xvfb-run', 'xauth'):
            self.write(self.root / 'usr/bin' / name, 'fixture')
        self.driver = self.root / 'usr/share/vulkan/icd.d/lvp_icd.x86_64.json'
        self.write(self.driver, json.dumps({'ICD': {
            'library_path': f'/usr/lib/{triple}/libvulkan_lvp.so', 'api_version': '1.9.999'}}))
        self.summary()

    @staticmethod
    def write(path, content):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)

    def summary(self, loader='1.4.341', device='1.4.354', kind='PHYSICAL_DEVICE_TYPE_CPU'):
        summary = (f'Vulkan Instance Version: {loader}\n\nDevices:\nGPU0:\n'
                   f'\tapiVersion = {device}\n\tdeviceType = {kind}\n')
        probe = self.root / 'usr/bin/vulkaninfo'
        self.write(probe, '#!/usr/bin/env python3\nprint(' + repr(summary) + ')\n')
        probe.chmod(0o755)

    def configure(self, output):
        # Configure an already extracted SDK. Its probe is a real subprocess.
        (self.root / 'at1-vulkan-packages.json').write_text('{}')
        env = dict(os.environ, GITHUB_ENV=str(output / 'environment'), GITHUB_PATH=str(output / 'path'))
        env.pop('MESA_VK_VERSION_OVERRIDE', None)
        return subprocess.run([sys.executable, CLI, 'configure', '--root', self.root,
                               '--archives', output, '--runtime', self.runtime, '--sdk', output],
                              env=env, capture_output=True, text=True)

    def test_workflow_uses_relocated_runtime_and_records_driver_capabilities(self):
        output = self.root.parent
        result = self.configure(output)
        self.assertEqual(result.returncode, 0, result.stderr)
        values = dict(line.split('=', 1) for line in (output / 'environment').read_text().splitlines())
        driver = json.loads(Path(values['VK_DRIVER_FILES']).read_text())
        self.assertEqual(Path(driver['ICD']['library_path']), self.libdir / 'libvulkan_lvp.so')
        layer = Path(values['VK_LAYER_PATH']) / 'VkLayer_khronos_validation.json'
        self.assertTrue(Path(json.loads(layer.read_text())['layer']['library_path']).is_file())
        observed = json.loads((self.runtime / 'vulkan-runtime.json').read_text())
        self.assertEqual(observed['device_apis'], [[1, 4, 354]])
        self.assertEqual(observed['loader_api'], [1, 4, 341])

    def test_unsuitable_device_is_reported_before_environment_is_published(self):
        output = self.root.parent
        for loader, device, kind, diagnosis in [
            ('1.3.275', '1.4.354', 'PHYSICAL_DEVICE_TYPE_CPU', 'Vulkan 1.4'),
            ('1.4.341', '1.3.290', 'PHYSICAL_DEVICE_TYPE_CPU', 'Vulkan 1.4'),
            ('1.4.341', '1.4.354', 'PHYSICAL_DEVICE_TYPE_DISCRETE_GPU', 'software device'),
        ]:
            with self.subTest(loader=loader, device=device, kind=kind):
                self.summary(loader, device, kind)
                result = self.configure(output)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(diagnosis, result.stderr)
                self.assertIn(device, (self.runtime / 'vulkan-summary.txt').read_text())
                self.assertFalse((output / 'environment').exists())


class ShaderProvisioningTests(unittest.TestCase):
    def test_shader_packages_use_configured_sources_when_available(self):
        import runpy
        from unittest.mock import patch

        cli = runpy.run_path(str(CLI))
        with patch('subprocess.run') as run:
            cli['install_shader_tools']()
        self.assertEqual([call.args[0] for call in run.call_args_list], [
            ['sudo', 'apt-get', 'update', '-qq', '-o', 'APT::Update::Error-Mode=any'],
            ['sudo', 'apt-get', 'install', '-y', '--no-install-recommends',
             'glslang-tools', 'spirv-tools'],
            ['glslangValidator', '--version'], ['spirv-val', '--version'],
        ])
        self.assertTrue(all(call.kwargs == {'check': True} for call in run.call_args_list))

    def test_unavailable_packages_recover_with_signed_official_archive(self):
        import runpy
        from unittest.mock import patch

        cli = runpy.run_path(str(CLI))
        # The reported failure: apt update succeeds, but no shader packages
        # are available from the runner's sources. Also cover update failure.
        for fail_at in ('install', 'update'):
            with self.subTest(fail_at=fail_at):
                calls = []
                archive_calls = []
                source_contents = []

                def run(command, **kwargs):
                    self.assertTrue(kwargs['check'])
                    calls.append(command)
                    source = next((arg.split('=', 1)[1] for arg in command
                                   if arg.startswith('Dir::Etc::sourcelist=')), None)
                    if source is not None:
                        archive_calls.append(command)
                        source_contents.append(Path(source).read_text())
                    elif command[:2] == ['sudo', 'apt-get'] and fail_at in command:
                        raise subprocess.CalledProcessError(100, command)
                    return subprocess.CompletedProcess(command, 0)

                with (patch('subprocess.run', side_effect=run),
                      patch('platform.freedesktop_os_release',
                            return_value={'ID': 'ubuntu', 'VERSION_CODENAME': 'resolute'}),
                      patch('subprocess.check_output', return_value='amd64\n')):
                    cli['install_shader_tools']()
                self.assertEqual(len(archive_calls), 2)
                self.assertEqual(archive_calls[0][:-4], archive_calls[1][:-5])
                self.assertEqual(archive_calls[0][-4:],
                                 ['update', '-qq', '-o', 'APT::Update::Error-Mode=any'])
                self.assertEqual(archive_calls[1][-5:],
                                 ['install', '-y', '--no-install-recommends',
                                  'glslang-tools', 'spirv-tools'])
                self.assertEqual(source_contents[0], source_contents[1])
                options = '[arch=amd64 signed-by=/usr/share/keyrings/ubuntu-archive-keyring.gpg]'
                self.assertEqual(source_contents[0].splitlines(), [
                    f'deb {options} https://archive.ubuntu.com/ubuntu resolute main universe',
                    f'deb {options} https://archive.ubuntu.com/ubuntu resolute-updates main universe',
                    f'deb {options} https://security.ubuntu.com/ubuntu resolute-security main universe',
                ])
                self.assertIn('Dir::Etc::sourceparts=-', archive_calls[0])
                self.assertEqual(calls[-2:], [['glslangValidator', '--version'], ['spirv-val', '--version']])

    def test_runtime_download_recovers_older_archive_packages_without_host_install(self):
        import runpy
        from unittest.mock import Mock, patch

        cli = runpy.run_path(str(CLI))
        with tempfile.TemporaryDirectory() as temporary:
            root, archives = Path(temporary) / 'root', Path(temporary) / 'archives'

            def download(arguments):
                # The fallback may resolve older archive candidates than the
                # runner's installed libraries, but may only download them.
                self.assertIn('--allow-downgrades', arguments)
                self.assertIn('--download-only', arguments)
                self.assertIn('--reinstall', arguments)
                self.assertIn(f'Dir::Cache::archives={archives}', arguments)
                self.assertEqual(arguments[arguments.index('install') + 1:], list(cli['PACKAGES']))
                for package in cli['PACKAGES']:
                    (archives / f'{package}.deb').touch()

            def run(command, **kwargs):
                if command[:2] == ['sudo', 'apt-get']:
                    raise subprocess.CalledProcessError(100, command)
                self.assertEqual(command[:2], ['dpkg-deb', '--extract'])
                self.assertEqual(command[-1], str(root))
                return subprocess.CompletedProcess(command, 0)

            fallback = Mock(side_effect=download)
            with (patch('subprocess.run', side_effect=run),
                  patch('subprocess.check_output', side_effect=lambda command, **kwargs:
                        Path(command[-1]).stem + '\t1.0'),
                  patch.dict(cli['apt_install'].__globals__, {'install_from_ubuntu_archive': fallback})):
                cli['prepare'](root, archives)
            fallback.assert_called_once()
            self.assertEqual(json.loads((root / cli['RECEIPT']).read_text()),
                             dict.fromkeys(cli['PACKAGES'], '1.0'))


class QmapWorkflowTests(unittest.TestCase):
    """Run CI's actual shell/CLI selection with only the GPU boundary replaced."""
    CASES = (
        'stock-stream', 'world-qmap-motion', 'world-uv-motion', 'particle-motion', 'complete-motion',
        'actor-cel-motion', 'ordinary-actor-cel-motion', 'mirrored-particle-motion', 'dialogue-motion',
        'ordinary-dialogue-motion', 'center-clip', 'alpha-edge', 'depth-layers', 'ordinary-discrete',
        'ordinary-feedback',
    )

    def setUp(self):
        self.bash = shutil.which('bash')
        if not self.bash:
            self.skipTest('requires the CI bash shell')
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.log = self.root / 'cases.txt'
        self.bin = self.root / 'bin'
        self.bin.mkdir()
        python = self.bin / 'python'
        python.write_text(f'#!{sys.executable}\n' + textwrap.dedent(f'''\
            import os
            from pathlib import Path
            import subprocess
            import sys
            import threading

            runner = 'tests/run_qmap_apron_vulkan.py'
            if runner not in sys.argv:
                # Other commands in this CI step have their own driver tests.
                raise SystemExit(0)
            sys.argv = sys.argv[sys.argv.index(runner):]
            sys.path.insert(0, {str(ROOT / 'tests')!r})
            import run_qmap_apron_vulkan as qmap

            qmap.build_painter = lambda *args, **kwargs: Path('qmap-fixture')
            qmap.library_path = lambda: Path('unused-sdk/lib/libat1_vulkan.so')
            qmap.sdk_root = lambda: Path('unused-sdk')

            # Windows append mode does not serialize the workers' seek/write pairs.
            log_lock = threading.Lock()
            def run_case(command, **kwargs):
                case = command[-1]
                with log_lock, open(os.environ['QMAP_CASE_LOG'], 'a', encoding='utf-8') as log:
                    log.write(case + '\\n')
                failure = os.environ.get('QMAP_FAILURE') if case == 'ordinary-dialogue-motion' else None
                return subprocess.CompletedProcess(command, 7 if failure == 'exit' else 0,
                    '[gpu] graphics API: Vulkan\\n',
                    'Validation Error: injected fixture failure\\n' if failure == 'validation' else '')

            qmap.subprocess.run = run_case
            qmap.main()
        '''))
        python.chmod(0o755)

    def workflow_script(self):
        lines = (ROOT / '.github/workflows/rendering-components.yml').read_text().splitlines()
        begin = lines.index('  native-gpu-smoke-shards:') + 1
        job = []
        for line in lines[begin:]:
            if line and not line.startswith('    '):
                break
            job.append(line)
        scripts = []
        for index, line in enumerate(job):
            if line.strip() != 'run: |':
                continue
            indentation = len(line) - len(line.lstrip())
            body = []
            for command in job[index + 1:]:
                if command.strip() and len(command) - len(command.lstrip()) <= indentation:
                    break
                body.append(command)
            script = textwrap.dedent('\n'.join(body))
            if 'tests/run_qmap_apron_vulkan.py' in script:
                scripts.append(script)
        self.assertEqual(len(scripts), 1, 'ordinary GPU smoke must run the Qmap driver once')
        return scripts[0]

    def run_workflow(self, failure=''):
        self.log.unlink(missing_ok=True)
        env = dict(os.environ, PATH=str(self.bin) + os.pathsep + os.environ.get('PATH', ''),
                   RUNNER_TEMP=str(self.root), QMAP_CASE_LOG=str(self.log), QMAP_FAILURE=failure,
                   AT1_TEST_CASE_JOBS='2')
        if os.name == 'nt':
            # Git Bash passes the shim's POSIX path to native Python.
            env.pop('MSYS_NO_PATHCONV', None)
            env.pop('MSYS2_ARG_CONV_EXCL', None)
        result = subprocess.run([self.bash, '--noprofile', '--norc', '-e', '-o', 'pipefail',
                                 '-c', self.workflow_script()], cwd=ROOT, env=env,
                                capture_output=True, text=True, timeout=15)
        return result, self.log.read_text().splitlines() if self.log.exists() else []

    def test_ordinary_ci_runs_all_qmap_source_families(self):
        result, cases = self.run_workflow()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertCountEqual(cases, self.CASES)

    def test_case_failure_reaches_the_ci_step_exit(self):
        for failure, diagnosis in (('exit', 'exit 7'), ('validation', 'Validation Error')):
            with self.subTest(failure=failure):
                result, cases = self.run_workflow(failure)
                self.assertNotEqual(result.returncode, 0, result.stdout)
                self.assertCountEqual(cases, self.CASES)
                self.assertIn('ordinary-dialogue-motion', result.stderr)
                self.assertIn(diagnosis, result.stderr)


if __name__ == '__main__':
    unittest.main()
