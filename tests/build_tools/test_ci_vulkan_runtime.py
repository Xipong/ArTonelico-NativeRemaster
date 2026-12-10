"""Behavioral checks for the relocated Vulkan CI runtime and its API gate."""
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
    def test_missing_shader_packages_enable_official_component(self):
        import runpy
        from unittest.mock import patch

        cli = runpy.run_path(str(CLI))
        for missing in (None, 'glslang-tools', 'spirv-tools'):
            with self.subTest(missing=missing):
                calls = []

                def run(command, **_):
                    calls.append(command)
                    return subprocess.CompletedProcess(command, int(command == ['apt-cache', 'show', missing]))

                with (patch('subprocess.run', side_effect=run),
                      patch('shutil.which', return_value=None)):
                    cli['install_shader_tools']()
                enable = ['sudo', 'add-apt-repository', '--no-update', '--yes', '--component', 'universe']
                install = ['sudo', 'apt-get', 'install', '-y', '--no-install-recommends',
                           'glslang-tools', 'spirv-tools']
                self.assertEqual(enable in calls, missing is not None)
                if missing:
                    self.assertEqual(calls[calls.index(enable) - 1][-1], 'software-properties-common')
                    self.assertLess(calls.index(enable), calls.index(install))
                    self.assertIn('APT::Update::Error-Mode=any', calls[calls.index(enable) + 1])
                self.assertEqual(calls[-3:], [install, ['glslangValidator', '--version'], ['spirv-val', '--version']])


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

            def run_case(command, **kwargs):
                case = command[-1]
                with open(os.environ['QMAP_CASE_LOG'], 'a', encoding='utf-8') as log:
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
        begin = lines.index('  native-gpu:') + 1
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
        self.assertEqual(len(scripts), 1, 'ordinary native-gpu must run the Qmap driver once')
        return scripts[0]

    def run_workflow(self, failure=''):
        self.log.unlink(missing_ok=True)
        env = dict(os.environ, PATH=str(self.bin) + os.pathsep + os.environ.get('PATH', ''),
                   RUNNER_TEMP=str(self.root), QMAP_CASE_LOG=str(self.log), QMAP_FAILURE=failure,
                   AT1_TEST_CASE_JOBS='2')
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
