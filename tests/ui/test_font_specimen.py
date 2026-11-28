"""Bundled-font, fixed24 specimen and optional real no-window Windows GDI checks.

Run through agent-storage. Set WINDOWS_CXX to the existing LLVM-MinGW compiler
for the real native lane. No game, HWND, system font install or runtime writes.
"""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import unittest

from PIL import Image, ImageDraw
from fontTools.ttLib import TTFont

PROJECT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(PROJECT / 'tools'))
import render_font_specimen as specimen

PROFILES = PROJECT / 'assets/fonts/profiles.json'
PRIVATE = Path('/home/xipong/agent-work-main/builds/ArTonelicoNative/private')


def command(args, success=True):
    result = subprocess.run([str(a) for a in args], capture_output=True, text=True, timeout=180)
    if success and result.returncode:
        raise AssertionError(f'{args}: {result.returncode}\n{result.stdout}\n{result.stderr}')
    return result


def winpath(path):
    return command(['wslpath', '-w', Path(path).resolve()]).stdout.strip()


class FontSpecimenTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if 'AGENT_OUT_DIR' not in os.environ:
            raise RuntimeError('Run through agent-storage')
        cls.out = Path(os.environ['AGENT_OUT_DIR']) / 'font-specimen'
        cls.out.mkdir()
        cls.config = json.loads(PROFILES.read_text(encoding='utf-8'))
        cls.profiles = cls.config['profiles']

    def test_exact_bundled_assets_and_names(self):
        for profile in self.profiles:
            with self.subTest(profile=profile['id']):
                font_path = PROJECT / profile['file']
                self.assertEqual(specimen.sha(font_path), profile['sha256'])
                sfnt = TTFont(font_path)
                self.assertEqual(sfnt['name'].getDebugName(1), profile['family'])
                self.assertEqual(sfnt['name'].getDebugName(4), profile['full_name'])
                self.assertEqual(sfnt['name'].getDebugName(5), profile['version'])
                self.assertEqual(sfnt['OS/2'].usWeightClass, profile['weight'])
                self.assertNotIn('fvar', sfnt)  # Delivered files need no axis support.

    def test_all_66_unclipped_distinct_and_quantized(self):
        self.assertEqual(len(set(specimen.RUSSIAN)), 66)
        for profile in self.profiles:
            with self.subTest(profile=profile['id']):
                font, report = specimen.font_report(PROJECT / profile['file'], profile['em_height_px'], profile['baseline_from_tile_top_px'], profile['weight'])
                self.assertEqual(report['distinct_nonempty_tiles'], 66)
                self.assertEqual(report['russian_ink_union'], profile['verification']['freetype_ink_union_exclusive_right_bottom'])
                for c in specimen.RUSSIAN:
                    tile, _ = specimen.glyph_tile(font, c, profile['baseline_from_tile_top_px'])
                    self.assertTrue(set(tile.tobytes()).issubset(set(range(0, 256, 17))))

    def test_known_22px_mplus_clipping_is_rejected(self):
        # The initial em22/baseline20 proposal genuinely failed at Й.
        font, _ = specimen.font_report(PROJECT / self.profiles[0]['file'], 20, 19, 500)
        too_large = type(font)(str(PROJECT / self.profiles[0]['file']), 22)
        with self.assertRaisesRegex(ValueError, 'clips'):
            specimen.glyph_tile(too_large, 'Й', 20)

    def test_fixed_24_advance_not_proportional(self):
        p = self.profiles[0]
        font, _ = specimen.font_report(PROJECT / p['file'], p['em_height_px'], p['baseline_from_tile_top_px'], p['weight'])
        self.assertEqual(specimen.line(font, 'Папа! Ты здесь?', 19).size, (24 * len('Папа! Ты здесь?'), 24))
        self.assertIsNone(specimen.glyph_tile(font, ' ', 19)[0].getbbox())

    def test_licenses_and_copyright_ship(self):
        for profile in self.profiles:
            with self.subTest(profile=profile['id']):
                path = PROJECT / profile['license_file']
                self.assertEqual(specimen.sha(path), profile['license_sha256'])
                license_text = path.read_text(encoding='utf-8')
                self.assertIn('SIL OPEN FONT LICENSE Version 1.1', license_text)
                self.assertIn('DISCLAIMER', license_text)
                copyright_text = (PROJECT / profile['copyright_file']).read_text(encoding='utf-8') if 'copyright_file' in profile else license_text
                self.assertIn('Copyright', copyright_text)

    def test_japanese_preservation_and_unverified_limits(self):
        self.assertTrue(all(self.config['preserve_original'].values()))
        self.assertEqual(self.config['default_profile'], self.profiles[0]['id'])
        for p in self.profiles:
            # A stored, explicitly scoped Windows result is distinct from this
            # CPU specimen test and must not imply Proton/Deck verification.
            self.assertIsInstance(p['verification']['game_verified'], bool)
            if p['verification']['game_verified']:
                scope = p['verification'].get('game_verification_scope')
                self.assertIsInstance(scope, str)
                self.assertTrue(scope.strip())
                self.assertIn('not full UI or game', scope)
            for flag in ['proton_verified', 'steam_deck_hardware_verified']:
                self.assertFalse(p['verification'][flag])
        self.assertEqual(self.config['legacy_contract']['outline_inside_tile_px'], 0)

    def test_punctuation_mapping_matches_documented_proposal(self):
        mapping = self.config['presentation_mapping_proposal']['map']
        self.assertEqual(mapping, specimen.LEGACY_MAP)
        self.assertTrue(self.config['presentation_mapping_proposal']['canonical_unicode_overlay_must_remain_unchanged'])
        for target in mapping.values():
            raw = target.encode('cp932', errors='strict')
            self.assertEqual(len(raw), 2)
            self.assertEqual(raw.decode('cp932'), target)

    @unittest.skipUnless((PRIVATE / 'retail-files/SLPS_256.04').exists(), 'private Japanese retail not available')
    def test_actual_source_bank_and_punctuation(self):
        bank = specimen.original_bank(PRIVATE / 'retail-files/SLPS_256.04')
        for c in self.config['presentation_mapping_proposal']['map'].values():
            self.assertIn(c, bank)
        self.assertIsNone(bank['　'].getbbox())
        self.assertFalse(set(specimen.RUSSIAN) & set(bank))
        self.assertEqual(specimen.source_line(bank, '親父ー！！').size, (24 * len('親父ー！！'), 24))

    @unittest.skipUnless(os.environ.get('WINDOWS_CXX'), 'WINDOWS_CXX not supplied; native lane not executed')
    def test_actual_private_windows_gdi_and_substitution_refusal(self):
        cxx = Path(os.environ['WINDOWS_CXX'])
        exe = self.out / 'font-gdi-probe.exe'
        command([cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-municode', winpath(PROJECT / 'tests/ui/font_gdi_probe.cpp'), '-o', winpath(exe), '-lgdi32', '-static'])
        exe.chmod(0o755)
        reports = []
        for profile in self.profiles:
            tiles = self.out / (profile['id'] + '.tiles')
            args = [exe, winpath(PROJECT / profile['file']), profile['family'], profile['em_height_px'], profile['baseline_from_tile_top_px'], profile['weight'], winpath(tiles)]
            report = json.loads(command(args).stdout)
            self.assertTrue(report['pass'])
            self.assertEqual(report['russian_distinct_tiles'], 66)
            self.assertEqual(report['text_metric_weight'], profile['weight'])
            self.assertEqual(report['ink_union'], profile['verification']['gdi_ink_union_exclusive_right_bottom'])
            raw = tiles.read_bytes()
            self.assertEqual(len(raw), 66 * 288)
            report.update(profile=profile['id'], family=profile['family'], font_sha256=specimen.sha(PROJECT / profile['file']), tiles_sha256=hashlib.sha256(raw).hexdigest(), probe_sha256=specimen.sha(PROJECT / 'tests/ui/font_gdi_probe.cpp'))
            reports.append(report)
            image = Image.new('RGB', (662, 422), specimen.BG)
            ImageDraw.Draw(image).text((12, 10), profile['family'] + ' / actual Windows GDI / 2x', fill=specimen.GOLD)
            for i in range(66):
                tile = Image.new('L', (24, 24))
                tile.putdata([((b >> shift) & 15) * 17 for b in raw[i * 288:(i + 1) * 288] for shift in (0, 4)])
                specimen.paint_mask(image, tile.resize((48, 48), Image.Resampling.NEAREST), (12 + (i % 11) * 58, 42 + (i // 11) * 62))
            image.save(self.out / (profile['id'] + '-gdi-66.png'))
            # Deliberately unresolvable face must not silently produce Arial/default.
            wrong_face = args.copy()
            wrong_face[2] = 'AT1DefinitelyMissingFont-987'
            self.assertNotEqual(command(wrong_face, success=False).returncode, 0)
        (self.out / 'gdi-receipt.json').write_text(json.dumps(reports, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    unittest.main(verbosity=2)
