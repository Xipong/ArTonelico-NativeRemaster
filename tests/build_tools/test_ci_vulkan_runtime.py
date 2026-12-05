"""Behavioral checks for the relocated Vulkan CI runtime and its API gate."""
import importlib.util
import json
import os
from pathlib import Path
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('ci_vulkan_runtime', ROOT / 'tools/ci_vulkan_runtime.py')
ci = importlib.util.module_from_spec(spec)
spec.loader.exec_module(ci)
TRIPLE = 'x86_64-linux-gnu'


class VulkanRuntimeTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name) / 'packages'
        self.runtime = Path(temporary.name) / 'runtime'
        self.libdir = self.root / 'usr/lib' / TRIPLE
        for name in ('libvulkan.so.1', 'libvulkan_lvp.so', 'libVkLayer_khronos_validation.so', 'libX11.so'):
            self.write(self.libdir / name, 'fixture')
        self.write(self.root / 'usr/include/X11/Xlib.h', 'fixture')
        self.write(self.root / 'usr/share/vulkan/explicit_layer.d/VkLayer_khronos_validation.json',
                   json.dumps({'layer': {'library_path': f'/usr/lib/{TRIPLE}/libVkLayer_khronos_validation.so'}}))
        for name in ('Xvfb', 'xvfb-run', 'xauth'):
            self.write(self.root / 'usr/bin' / name, 'fixture')
        self.driver = self.root / 'usr/share/vulkan/icd.d/lvp_icd.x86_64.json'
        self.write(self.driver, json.dumps({'ICD': {
            'library_path': f'/usr/lib/{TRIPLE}/libvulkan_lvp.so', 'api_version': '1.9.999'}}))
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

    def test_relocated_runtime_uses_its_loader_driver_and_validation_layers(self):
        environment = ci.runtime_environment(self.root, self.runtime, TRIPLE,
                                             {'PATH': '/usr/bin', 'LD_LIBRARY_PATH': '/prior'})
        self.assertEqual(environment['LD_LIBRARY_PATH'], f'{self.libdir}:/prior')
        self.assertEqual(environment['VK_DRIVER_FILES'], environment['VK_ICD_FILENAMES'])
        relocated = json.loads(Path(environment['VK_DRIVER_FILES']).read_text())
        self.assertEqual(relocated['ICD']['library_path'], str(self.libdir / 'libvulkan_lvp.so'))
        self.assertEqual(json.loads(self.driver.read_text())['ICD']['library_path'],
                         f'/usr/lib/{TRIPLE}/libvulkan_lvp.so')
        self.assertTrue(Path(environment['VK_LAYER_PATH']).is_dir())
        validation = json.loads((Path(environment['VK_LAYER_PATH']) / 'VkLayer_khronos_validation.json').read_text())
        self.assertEqual(validation['layer']['library_path'], str(self.libdir / 'libVkLayer_khronos_validation.so'))
        self.assertNotIn('AT1_VK_VALIDATION', environment)

    def test_actual_vulkaninfo_versions_are_recorded(self):
        _, report = ci.configure(self.root, self.runtime, TRIPLE, dict(os.environ))
        self.assertEqual(report, {'loader_api': (1, 4, 341), 'device_apis': [(1, 4, 354)]})
        self.assertTrue((self.runtime / 'vulkan-summary.txt').is_file())
        self.assertEqual(json.loads((self.runtime / 'vulkan-runtime.json').read_text())['loader_api'],
                         [1, 4, 341])

    def test_an_explicit_layer_keeps_the_loader_and_rejects_an_old_validator(self):
        root = self.root.parent / 'validation'
        library = root / 'usr/lib' / TRIPLE / 'libVkLayer_khronos_validation.so'
        self.write(library, 'new layer')
        self.write(root / 'usr/share/vulkan/explicit_layer.d/VkLayer_khronos_validation.json',
                   json.dumps({'layer': {'library_path': library.name}}))
        with self.assertRaisesRegex(RuntimeError, 'validation layer 1.4.363'):
            ci.configure(self.root, self.runtime, TRIPLE, dict(os.environ), root)
        probe = self.root / 'usr/bin/vulkaninfo'
        with probe.open('a') as f:
            f.write("print('VK_LAYER_KHRONOS_validation Khronos Validation Layer 1.4.363  version 1')\n")
        env, report = ci.configure(self.root, self.runtime, TRIPLE, dict(os.environ), root)
        self.assertEqual(report['validation_layer_api'], (1, 4, 363))
        relocated = Path(env['VK_LAYER_PATH']) / 'VkLayer_khronos_validation.json'
        self.assertEqual(json.loads(relocated.read_text())['layer']['library_path'], str(library))
        self.assertEqual(env['LD_LIBRARY_PATH'].split(':')[0], str(self.libdir))

    def test_manifest_version_cannot_hide_an_old_loader_or_device(self):
        for loader, device in [('1.3.275', '1.4.354'), ('1.4.341', '1.3.290')]:
            with self.subTest(loader=loader, device=device):
                self.summary(loader=loader, device=device)
                with self.assertRaisesRegex(RuntimeError, 'Vulkan 1.4 is required'):
                    ci.configure(self.root, self.runtime, TRIPLE, dict(os.environ))

    def test_future_versions_remain_accepted(self):
        self.summary(loader='1.5.0', device='1.5.12')
        _, report = ci.configure(self.root, self.runtime, TRIPLE, dict(os.environ))
        self.assertEqual(report['device_apis'], [(1, 5, 12)])

    def test_missing_loader_is_not_replaced_by_a_system_fallback(self):
        (self.libdir / 'libvulkan.so.1').unlink()
        with self.assertRaisesRegex(RuntimeError, 'Incomplete Vulkan runtime'):
            ci.runtime_environment(self.root, self.runtime, TRIPLE, {})

    def test_driver_load_error_preserves_probe_diagnostics(self):
        probe = self.root / 'usr/bin/vulkaninfo'
        self.write(probe, '#!/usr/bin/env python3\nimport sys\nprint("driver load failed", file=sys.stderr)\nsys.exit(1)\n')
        with self.assertRaisesRegex(RuntimeError, 'driver load failed'):
            ci.configure(self.root, self.runtime, TRIPLE, dict(os.environ))
        self.assertIn('driver load failed', (self.runtime / 'vulkan-summary.txt').read_text())

    def test_version_override_is_rejected(self):
        with self.assertRaisesRegex(RuntimeError, 'version override'):
            ci.runtime_environment(self.root, self.runtime, TRIPLE,
                                   {'MESA_VK_VERSION_OVERRIDE': '1.4'})

    def test_wrong_device_or_missing_enumeration_is_rejected(self):
        self.summary(kind='PHYSICAL_DEVICE_TYPE_DISCRETE_GPU')
        with self.assertRaisesRegex(RuntimeError, 'software device'):
            ci.configure(self.root, self.runtime, TRIPLE, dict(os.environ))
        with self.assertRaisesRegex(RuntimeError, 'did not enumerate'):
            ci.verify_summary('Vulkan Instance Version: 1.4.341\n')


if __name__ == '__main__':
    unittest.main()
