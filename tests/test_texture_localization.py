"""Controlled CPU + real Win32 embedded player tests. No game, GPU, HWND or input.
Fixture keys/artwork do NOT establish translated opening coverage.
"""
from pathlib import Path
import json
import os
import subprocess
import unittest
import test_native_hd as hd
import test_port_launcher as launcher

P = Path(__file__).resolve().parents[1]

class TextureLocalizationCPU(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        hd.NativeHD.setUpClass()
        cls.backend = hd.NativeHD()
        cls.binary = hd.NativeHD.compile(P/'tests/texture_localization_cpu.cpp', 'texture-localization')

    @classmethod
    def tearDownClass(cls):
        hd.NativeHD.tearDownClass()

    def test_native_source_exact_key_priority_and_retained_replacement_owners(self):
        result = self.backend.run_binary(self.binary, [hd.NativeHD.out/'locale'])
        self.assertIn('TEXTURE_LOCALIZATION_CPU PASS', result.stdout)

    def test_production_wgsl_sampling_arithmetic(self):
        self.backend.test_production_wgsl_bc_and_fractional_sampling_arithmetic()

    def test_owned_sources_keep_frozen_dds_names_and_palette_history(self):
        self.backend.test_owned_sources_keep_frozen_dds_names_and_palette_history()

class TextureLocalizationLauncher(launcher.LauncherTests):
    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        cls.ru_textures = cls.fixture/'localization/ru-opening/textures'
        cls.ru_textures.mkdir()
        (cls.ru_textures/'1-2-00000893.dds').write_bytes(b'controlled observer file; never a production DDS')

    def call(self, *args, **kwargs):
        try:
            return super().call(*args, **kwargs)
        except AssertionError as e:
            # WSL occasionally fails BEFORE Windows process creation. Retry only
            # that exact transport error, never launcher failures/invalid JSON.
            if 'UtilAcceptVsock:273: accept4 failed 110' not in str(e):
                raise
            return super().call(*args, **kwargs)

    def test_texture_locale_plan_gates_no_hd_and_custom_text(self):
        envkey = 'PS2_AT1_TEXTURE_LOCALE_ROOT'
        for lang,expected in [('ru-opening',True),('japanese',False)]:
            result,p = self.call('--dry-run','--language',lang,'--no-hd')
            self.assertEqual(result.returncode,0,p)
            self.assertEqual(p['environment'].get(envkey,''),launcher.builder.winpath(self.ru_textures) if expected else '')
            self.assertFalse(p['environment'].get('PS2_NATIVE_TEXTURES'))
        result,p = self.call('--dry-run','--text-package',launcher.builder.winpath(self.text_package),'--text-mode','present')
        self.assertEqual(result.returncode,0,p)
        self.assertNotIn(envkey,p['environment'])
        pack = self.root/'external pack';pack.mkdir()
        result,p = self.call('--dry-run','--language','ru-opening','--textures',launcher.builder.winpath(pack))
        self.assertEqual(result.returncode,0,p)
        self.assertEqual(p['environment']['PS2_NATIVE_TEXTURES'],launcher.builder.winpath(pack))
        self.assertEqual(p['environment'][envkey],launcher.builder.winpath(self.ru_textures))

    def test_texture_locale_embedded_callback_inherited_environment_and_no_hd(self):
        env = self.winenv.copy();env['PS2_AT1_TEXTURE_LOCALE_ROOT']='inherited-unowned'
        env['WSLENV'] += ':PS2_AT1_TEXTURE_LOCALE_ROOT'
        config = self.root/'locale-noHD.ini'
        config.write_text('[launcher]\ntextures=missing external pack\n',encoding='utf-8')
        before = config.read_bytes()
        for lang in ('ru-opening','japanese'):
            data = self.root/('locale-child-'+lang)
            result,p = self.call('--config',launcher.builder.winpath(config),'--no-hd','--language',lang,'--user-data',launcher.builder.winpath(data),env=env)
            self.assertEqual(result.returncode,37,p)
            log = data/'logs'/Path(p['log'].replace('\\','/')).name
            observed = json.loads(log.read_text())['environment']
            self.assertEqual(observed['PS2_AT1_TEXTURE_LOCALE_ROOT'],launcher.builder.winpath(self.ru_textures) if lang=='ru-opening' else '')
            self.assertEqual(observed['PS2_NATIVE_TEXTURES'],'')
            self.assertEqual(config.read_bytes(),before)

    def test_texture_locale_missing_payload_overlap_and_wrong_root(self):
        moved = self.ru_textures.with_name('held-textures')
        self.ru_textures.rename(moved)
        try:
            result,p = self.call('--dry-run','--language','ru-opening')
            self.assertEqual(result.returncode,0,p)
            self.assertNotIn('PS2_AT1_TEXTURE_LOCALE_ROOT',p['environment'])
            self.ru_textures.write_bytes(b'not directory')
            result,p = self.call('--dry-run','--language','ru-opening')
            self.assertEqual(result.returncode,2,p)
            self.assertIn('texture locale root must be a directory',p['error'])
            self.ru_textures.unlink()
        finally:
            moved.rename(self.ru_textures)
        result,p = self.call('--dry-run','--language','ru-opening','--user-data',launcher.builder.winpath(self.ru_textures))
        self.assertEqual(result.returncode,2,p)
        self.assertIn('texture locale and user-data must not overlap',p['error'])

# Keep the run narrow while reusing unchanged old CLI/source/custom-package controls.
def load_tests(loader, tests, pattern):
    suite = loader.loadTestsFromTestCase(TextureLocalizationCPU)
    selected = [name for name in dir(TextureLocalizationLauncher) if name.startswith('test_texture_locale_')]
    selected += ['test_production_rejects_synthetic_component_elf_no_bypass',
                 'test_no_hd_conflicts_duplicates_and_current_help',
                 'test_ru_opening_conflicts_invalid_language_and_cli_precedence',
                 'test_nested_reparse_refusal_before_mutation']
    suite.addTests(TextureLocalizationLauncher(name) for name in selected)
    return suite

if __name__ == '__main__': unittest.main()
