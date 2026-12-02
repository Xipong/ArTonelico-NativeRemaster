"""Composed attack-banner owner + retail consumer slices (no game window).

AT1_GENERATED accepts raw AOT from portable --aot or an explicit post-UI
composition. Use raw bodies for the other calls to isolate the selected UI
owner. AT1_RAW_GENERATED optionally overrides those consumer inputs.
"""
import hashlib
import importlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

PROJECT = Path(__file__).resolve().parents[2]
WORKSPACE = next((parent for parent in PROJECT.parents if (parent / 'scripts/agent-python').is_file()),
                 PROJECT.parents[1])
PRIVATE = Path(os.environ.get('AT1_PRIVATE_ROOT', WORKSPACE / 'builds/ArTonelicoNative/private'))
ELF = Path(os.environ.get('AT1_ELF', PRIVATE / 'retail-files/SLPS_256.04'))
RAW = Path(os.environ['AT1_RAW_GENERATED']) if 'AT1_RAW_GENERATED' in os.environ else None
GENERATED = Path(os.environ['AT1_GENERATED']) if 'AT1_GENERATED' in os.environ else None
LEGACY_RAW = PRIVATE / 'generated/retail-2f0a3fe2-text-ascii'
ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'

SPANS = {
    '0004': [(0x1138b4, 0x1138f4)],
    '0005': [(0x1163b0, 0x116420), (0x116510, 0x116690), (0x11724c, 0x117358), (0x117638, 0x117648),
             (0x117d6c, 0x117e70)],
    '0006': [(0x118fe4, 0x119088)],
    '0007': [(0x11e0ec, 0x11e2dc), (0x11e34c, 0x11e3ac), (0x11e3d4, 0x11e560), (0x11e68c, 0x11e6d4)],
    '0008': [(0x123b90, 0x123bd8)],
    '000C': [(0x131a8c, 0x131bb4), (0x1325d0, 0x1327f4)],
    '000E': [(0x138224, 0x138298)],
    '000F': [(0x13ce60, 0x13d02c), (0x13d1d8, 0x13d268), (0x13d27c, 0x13d2c0)],
    '0020': [(0x183dec, 0x183e30)],
    '003D': [(0x1f4318, 0x1f4370)],
    '006E': [(0x2b9850, 0x2b9948), (0x2b9980, 0x2b99f8)],
    '00B5': [(0x3d7064, 0x3d71a0)],
}


def caption_inputs(instrument):
    owner = GENERATED / instrument.ATTACK_CAPTION_UNIT if GENERATED else None
    composed = (GENERATED if owner and owner.is_file() and
                instrument.ATTACK_CAPTION_PUBLISH in owner.read_text() else None)
    raw = RAW or (GENERATED if not composed else None) or LEGACY_RAW
    return composed, raw


def compose_ui_stage(raw, output):
    build = importlib.import_module('build_windows')
    for mode, receipt_name in build.NATIVE_TRANSFORMS:
        destination = output / mode
        script = build.hook_script(mode)
        if mode in ('text', 'widescreen', 'fmv', 'ui_text'):
            instrument = importlib.import_module(script.stem)
            receipt = instrument.instrument(raw, destination, ELF, instrument.snapshot(raw, ELF))
        else:
            options = {'desktop_modal': True} if mode in ('pointer', 'recipe_pointer') else {}
            receipt = build.apply_api_transform(script, raw, destination, ELF, **options)
        path = destination / receipt_name
        if path.is_file():
            assert json.loads(path.read_text()) == receipt, mode
        else:
            path.write_text(json.dumps(receipt, indent=2) + '\n')
        if mode == 'ui_text':
            assert receipt['attack_caption']['unit'] == 'unit_006E.cpp'
            return destination
        raw = destination
    raise AssertionError('ui_text is missing from the production transform order')


def slices(composed, retail):
    parts = ['#include "units.hpp"\n#include "at1_ui_text.hpp"\n#include <stdexcept>\nnamespace gen { using namespace ps2;\n',
             'void caption_sink(Cpu &, unsigned); void chrome_sink(Cpu &);\n']
    referenced = set()
    for unit, ranges in SPANS.items():
        src = ((composed if unit=='006E' else retail) / f'unit_{unit}.cpp').read_text()
        body = ''
        for a, b in ranges:
            start, stop = f'L_{a:08X}:', f'L_{b:08X}:'
            body += src[src.index(start):src.index(stop)]
            if f'goto {stop[:-1]};' not in body:
                body += f'{stop} throw std::runtime_error("omitted fallthrough {b:08x}");\n'
        if unit == '0008':
            # Type-25 chrome has now built its real bounded plate layout.
            assert body.count('L_00123BD8:') == 1
            body = body[:body.index('L_00123BD8:')] + 'L_00123BD8: chrome_sink(c); return;\n'
        if unit == '000C':
            body += 'L_0013233C: caption_sink(c, depth); return;\n'
        if unit == '000F' and 'L_0013D2C0:' not in body:
            body += 'L_0013D2C0: c.pc=c.r[31].w[0]; return;\n'
        if unit == '0007' and 'L_0011E6CC:' not in body:
            body += 'L_0011E6CC: c.pc=c.r[31].w[0]; return;\n'
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        for label in sorted(set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels):
            body += f'{label}: throw std::runtime_error("omitted edge {unit}:{label}");\n'
        cases = ''.join(f'case {n}u: goto {label};\n' for n, label in
                        re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);', src) if label in labels)
        manifest = re.search(rf'const std::uint16_t entries_{unit}\[4096\] = \{{.*?\n\}};', src, re.S)
        assert manifest is not None, f'missing entry table for {unit}'
        table = manifest[0]
        parts += [table, f'\nvoid unit_{unit}(Cpu &c, unsigned entry, unsigned depth) {{\n',
                  f'dispatch_entry: switch(entry) {{\n{cases}default: throw std::runtime_error("omitted entry {unit}:"+std::to_string(entry));\n}}\n',
                  body, '}\n']
        referenced.update(re.findall(r'unit_([0-9A-F]{4})\(', body))
    for unit in sorted(referenced - SPANS.keys()):
        parts.append(f'void unit_{unit}(Cpu &, unsigned, unsigned) {{throw std::runtime_error("omitted unit {unit}");}}\n')
    parts.append('}\n')
    return ''.join(parts)


class AttackCaption(unittest.TestCase):
    def setUp(self):
        tools = str(PROJECT/'tools')
        sys.path.insert(0, tools)
        self.addCleanup(sys.path.remove, tools)

    @unittest.skipUnless(ELF.is_file(), 'requires retail ELF and raw AOT fixture')
    def test_changed_original_caption_producers_are_refused(self):
        instrument = importlib.import_module('instrument_ui_text_units')
        _, raw = caption_inputs(instrument)
        owner = raw / instrument.ATTACK_CAPTION_UNIT
        if not owner.is_file():
            self.skipTest('requires raw AOT fixture')
        image = instrument.active_profile().validate(ELF.read_bytes())
        stock = owner.read_text()
        output = instrument.instrument_attack_caption(stock, image)
        edge = instrument.ATTACK_CAPTION_EDGE
        update = 'L_002B9980:\n    set32(c.r[29], c.r[29].w[0] - 32u);'
        for drift in (stock.replace(edge, edge.replace('+ 54u', '+ 55u'), 1),
                      stock.replace(update, update.replace('- 32u', '- 48u'), 1), output):
            self.assertNotEqual(drift, stock)
            with self.assertRaisesRegex(ValueError, 'AOT|duplicate'):
                instrument.instrument_attack_caption(drift, image)

    @unittest.skipUnless(shutil.which('clang++') and ELF.is_file() and GENERATED,
                         'requires clang++, retail ELF and raw or post-UI AT1_GENERATED')
    def test_retail_caption_producer_and_consumer(self):
        assert GENERATED is not None
        instrument = importlib.import_module('instrument_ui_text_units')
        composed, raw = caption_inputs(instrument)
        self.assertEqual(hashlib.sha256(ELF.read_bytes()).hexdigest(), ELF_SHA256)
        self.assertTrue((raw/'units.hpp').is_file(), 'missing raw AOT consumer inputs')
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            if composed is None:
                composed = compose_ui_stage(raw, out)
            owner = (composed/instrument.ATTACK_CAPTION_UNIT).read_text()
            code = out / 'caption_aot.cpp'
            code.write_text(slices(composed, raw))
            exe = out / 'caption'
            subprocess.run(['clang++', '-std=c++20', '-O1', '-w', '-ffunction-sections', '-fdata-sections',
                            '-DCAPTION_AOT', '-I', PROJECT/'native', '-I', PROJECT/'upstream/runtime/runtime/include',
                            '-I', raw, PROJECT/'tests/ui/native_attack_caption_cpu.cpp', code,
                            PROJECT/'native/at1_story_controls.cpp', PROJECT/'native/at1_font_raster.cpp',
                            '-Wl,--gc-sections', '-o', exe], check=True, timeout=90)
            subprocess.run([exe, ELF], check=True, timeout=20)
            campaign = importlib.import_module('compile_campaign_targets')
            authored = campaign.story.load_json(PROJECT/'localization/ru-campaign/ui.targets.json')
            image = ELF.read_bytes()
            payload, _ = campaign.ui.compile_package(image, campaign.ui_catalog(image, authored))
            package = out/'ui.at1ui'
            package.write_bytes(payload)
            subprocess.run([exe, ELF, package], check=True, timeout=20)


if __name__ == '__main__':
    unittest.main()
