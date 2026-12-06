"""Behavioral checks for the relocated Vulkan CI runtime and its API gate."""
import subprocess
import shutil
import sys
import json
import os
from pathlib import Path
import tempfile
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


if __name__ == '__main__':
    unittest.main()
