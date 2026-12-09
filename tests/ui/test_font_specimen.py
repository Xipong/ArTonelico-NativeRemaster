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
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from retail_test_inputs import private_path

from PIL import Image, ImageDraw, ImageFont
from fontTools.ttLib import TTFont

PROJECT = Path(__file__).resolve().parents[2]

PROFILES = PROJECT / 'assets/fonts/profiles.json'
ELF = private_path('retail-files/SLPS_256.04', 'AT1_ELF')


RUSSIAN = ''.join(chr(c) for c in range(0x410, 0x450)) + 'Ёё'
BG = (19, 22, 34)
INK = (246, 244, 235)
GOLD = (217, 185, 124)


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def glyph_tile(font: ImageFont.FreeTypeFont, char: str, baseline: int = 20):
    """Center ink horizontally, fixed baseline; reject clipping BEFORE cropping.

    anchor=ls: origin is the left-side baseline. Native GDI must use its own
    actual black-box metrics, not FreeType's bearing or ascender as baseline.
    """
    bounds = font.getbbox(char, anchor='ls')
    width = bounds[2] - bounds[0]
    x = (24 - width) // 2 - bounds[0]
    placed = (x + bounds[0], baseline + bounds[1], x + bounds[2], baseline + bounds[3])
    if char != ' ' and (placed[0] < 0 or placed[1] < 0 or placed[2] > 24 or placed[3] > 24):
        raise ValueError(f'{char!r} clips 24x24 at {placed}')
    tile = Image.new('L', (24, 24))
    ImageDraw.Draw(tile).text((x, baseline), char, font=font, fill=255, anchor='ls')
    # Match the game's 16-level/4-bpp coverage. This is NOT LCD subpixel AA.
    tile = tile.point(lambda p: ((p * 15 + 127) // 255) * 17)
    return tile, placed


def line(font, text, baseline=20):
    image = Image.new('L', (24 * len(text), 24))
    for i, char in enumerate(text):
        tile, _ = glyph_tile(font, char, baseline)
        image.paste(tile, (24 * i, 0))
    return image


def paint_mask(image, mask, position, color=INK):
    image.paste(color, position, mask)


def original_bank(elf_path: Path):
    data = elf_path.read_bytes()
    expected = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    if hashlib.sha256(data).hexdigest() != expected:
        raise ValueError('Not the bound Japanese retail ELF')
    lookup = data[0x545ef0:0x545ef0 + 4558]
    bank = {}
    for i in range(0, len(lookup), 2):
        code = lookup[i:i + 2].decode('cp932')
        raw = data[0x5470c0 + (i // 2) * 288:0x5470c0 + (i // 2 + 1) * 288]
        tile = Image.new('L', (24, 24))
        tile.putdata([((b >> shift) & 15) * 17 for b in raw for shift in (0, 4)])
        bank[code] = tile
    return bank


def source_line(bank, text):
    image = Image.new('L', (24 * len(text), 24))
    for i, char in enumerate(text):
        if char not in bank:
            raise ValueError(f'Original FontList has no {char!r}')
        image.paste(bank[char], (24 * i, 0))
    return image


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
                self.assertEqual(sha(font_path), profile['sha256'])
                sfnt = TTFont(font_path)
                self.assertTrue(all(ord(c) in sfnt.getBestCmap() for c in RUSSIAN))
                self.assertEqual(sfnt['name'].getDebugName(1), profile['family'])
                self.assertEqual(sfnt['name'].getDebugName(4), profile['full_name'])
                self.assertEqual(sfnt['name'].getDebugName(5), profile['version'])
                self.assertEqual(sfnt['OS/2'].usWeightClass, profile['weight'])
                self.assertNotIn('fvar', sfnt)  # Delivered files need no axis support.

    def test_all_66_unclipped_distinct_and_quantized(self):
        self.assertEqual(len(set(RUSSIAN)), 66)
        for profile in self.profiles:
            with self.subTest(profile=profile['id']):
                font = ImageFont.truetype(str(PROJECT / profile['file']), profile['em_height_px'])
                samples = [glyph_tile(font, c, profile['baseline_from_tile_top_px']) for c in RUSSIAN]
                self.assertTrue(all(tile.getbbox() for tile, _ in samples))
                self.assertEqual(len({tile.tobytes() for tile, _ in samples}), 66)
                bounds = [bounds for _, bounds in samples]
                union = [min(b[0] for b in bounds), min(b[1] for b in bounds),
                         max(b[2] for b in bounds), max(b[3] for b in bounds)]
                self.assertEqual(union, profile['verification']['freetype_ink_union_exclusive_right_bottom'])
                for tile, _ in samples:
                    self.assertTrue(set(tile.tobytes()).issubset(set(range(0, 256, 17))))

    def test_known_22px_mplus_clipping_is_rejected(self):
        # The initial em22/baseline20 proposal genuinely failed at Й.
        too_large = ImageFont.truetype(str(PROJECT / self.profiles[0]['file']), 22)
        with self.assertRaisesRegex(ValueError, 'clips'):
            glyph_tile(too_large, 'Й', 20)

    def test_fixed_24_advance_not_proportional(self):
        p = self.profiles[0]
        font = ImageFont.truetype(str(PROJECT / p['file']), p['em_height_px'])
        self.assertEqual(line(font, 'Папа! Ты здесь?', 19).size, (24 * len('Папа! Ты здесь?'), 24))
        self.assertIsNone(glyph_tile(font, ' ', 19)[0].getbbox())

    def test_licenses_and_copyright_ship(self):
        for profile in self.profiles:
            with self.subTest(profile=profile['id']):
                path = PROJECT / profile['license_file']
                self.assertEqual(sha(path), profile['license_sha256'])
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

    @unittest.skipUnless(ELF is not None and ELF.is_file(), 'private Japanese retail not available')
    def test_actual_source_bank_and_punctuation(self):
        bank = original_bank(ELF)
        for c in '親父ー！！ライナーだめだ、開かない。完全に封鎖されてる。　':
            self.assertIn(c, bank)
        self.assertIsNone(bank['　'].getbbox())
        self.assertFalse(set(RUSSIAN) & set(bank))
        self.assertEqual(source_line(bank, '親父ー！！').size, (24 * len('親父ー！！'), 24))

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
            report.update(profile=profile['id'], family=profile['family'], font_sha256=sha(PROJECT / profile['file']), tiles_sha256=hashlib.sha256(raw).hexdigest(), probe_sha256=sha(PROJECT / 'tests/ui/font_gdi_probe.cpp'))
            reports.append(report)
            image = Image.new('RGB', (662, 422), BG)
            ImageDraw.Draw(image).text((12, 10), profile['family'] + ' / actual Windows GDI / 2x', fill=GOLD)
            for i in range(66):
                tile = Image.new('L', (24, 24))
                tile.putdata([((b >> shift) & 15) * 17 for b in raw[i * 288:(i + 1) * 288] for shift in (0, 4)])
                paint_mask(image, tile.resize((48, 48), Image.Resampling.NEAREST), (12 + (i % 11) * 58, 42 + (i // 11) * 62))
            image.save(self.out / (profile['id'] + '-gdi-66.png'))
            # Deliberately unresolvable face must not silently produce Arial/default.
            wrong_face = args.copy()
            wrong_face[2] = 'AT1DefinitelyMissingFont-987'
            self.assertNotEqual(command(wrong_face, success=False).returncode, 0)
        (self.out / 'gdi-receipt.json').write_text(json.dumps(reports, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    unittest.main(verbosity=2)
