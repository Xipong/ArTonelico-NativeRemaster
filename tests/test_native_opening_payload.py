"""Full retained RU opening V3/UI, actual no-window Windows acceptance.

Run with an isolated AGENT_OUT_DIR and explicit AT1_PRIVATE_ROOT. The retained
authoring inputs must reproduce the canonical checkout packages. No game/GS,
source archive or runtime edits.
"""
from __future__ import annotations
import collections
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import unittest
from retail_test_inputs import private_path

PROJECT = Path(__file__).resolve().parents[1]
PRIVATE = private_path('')
DELIVERY = PRIVATE / 'localization/ru-opening/delivery' if PRIVATE else None
CANONICAL_UI = PROJECT / 'localization/ru-opening/basic-ui.at1ui'
CANONICAL_STORY = PROJECT / 'localization/ru-opening/opening.at1ru'
EXPECTED_STORY = '9228a1c25d1b9adcf929d88595ecbedb386e7f5ffb2a7a5f4d1c0985e6d166b7'
EXPECTED_WORKBOOK_UI = 'ae26b10c8e7a14a1ed1d0455a112f19d50d963eb3a4efe80d5932febf6b9a43e'
EXPECTED_UI = '0c63d4fcd3976a06fdccbe827e4576c78cf15e863c00c03312b3d9c03b26ab8c'
SYSTEM_UI_EDITS = PROJECT/'config/ru-system-ui-edits.json'
FONT = PROJECT / 'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf'
sys.path.insert(0, str(PROJECT / 'tools'))
from windows_toolchain import DEFAULT_CXX
import compile_native_text_overlay as story
import compile_native_ui_text as ui
COMPILER = Path(os.environ.get('WINDOWS_CXX') or DEFAULT_CXX)


def digest(path):
    h = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(1 << 20), b''):
            h.update(block)
    return h.hexdigest()


def command(args, **kwargs):
    result = subprocess.run(list(map(str, args)), capture_output=True, text=True,
                            encoding='utf-8', errors='replace', timeout=600, **kwargs)
    if result.returncode:
        raise AssertionError(f'exit={result.returncode}: {args}\n{result.stdout}\n{result.stderr}')
    return result


def winpath(path):
    return command(['wslpath', '-w', str(Path(path).resolve())]).stdout.strip()


def package_rows(data):
    if data[:8] != b'AT1RU03\0' or data[-32:] != hashlib.sha256(data[:-32]).digest():
        raise AssertionError('V3 magic/footer')
    count, = struct.unpack_from('<I', data, 104)
    pos = 108
    rows = []
    for _ in range(count):
        event, ordinal, offset, ns, nt, ne = struct.unpack_from('<6I', data, pos)
        evd_hash, source_hash = data[pos+24:pos+56], data[pos+56:pos+88]
        pos += 88
        evd, replacement = data[pos:pos+ne], data[pos+ne:pos+ne+nt]
        if hashlib.sha256(evd).digest() != evd_hash or hashlib.sha256(evd[offset:offset+ns]).digest() != source_hash:
            raise AssertionError('embedded source identity hash')
        if ordinal & 0x80000000:
            key = f'Event/{event}.evd:choice/{(ordinal >> 16) & 0x7fff}/{ordinal & 0xffff}'
        else:
            key = f'Event/{event}.evd:dialogue/{ordinal}'
        rows.append((key, replacement))
        pos += ne + nt
    if pos != len(data)-32:
        raise AssertionError('V3 EOF')
    return rows


class NativeOpeningPayloadTests(unittest.TestCase):
    def test_retained_full_opening_native_windows(self):
        if PRIVATE is None or not all((PRIVATE / name).is_file() for name in (
                'retail-files/SLPS_256.04', 'retail-files/RPK.BIN', 'localization/retail-catalog.json',
                'localization/ru-opening/delivery/opening-ru.overlay.json',
                'localization/ru-opening/delivery/basic-ui-ru.source-bound.json')):
            self.skipTest('explicit AT1_PRIVATE_ROOT with retail sources and opening authoring inputs required')
        if not COMPILER.is_file():
            self.skipTest('Windows compiler required through WINDOWS_CXX, AT1_WINDOWS_CXX or AT1_SDK_ROOT')
        self.assertIn('AGENT_OUT_DIR', os.environ, 'run through agent-storage')
        out = Path(os.environ['AGENT_OUT_DIR']) / 'opening-payload'
        out.mkdir(exist_ok=False)
        receipt = {'format': 'at1-full-opening-native-gate-v1', 'pass': False,
                   'scope': 'actual native Windows no-window package admission/layout/source-bound publication; controlled RAM/parser/heap boundary',
                   'not_verified': ['game boot', 'dynamic actual game geometry', 'GS or visual acceptance',
                                    'full story chronology', 'all 264 UI runtime consumers', 'native choice outcome execution',
                                    'actual guest heap allocator (covered separately)']}
        result_path = out / 'native-result.txt'
        result_path.write_text('NOT EXECUTED\n', encoding='utf-8')
        sources = [PROJECT / n for n in (
            'native/at1_text_overlay.cpp', 'native/at1_text_overlay.hpp', 'native/at1_text_heap.hpp',
            'native/at1_font_raster.cpp', 'native/at1_font_raster.hpp',
            'native/at1_ui_text.cpp', 'native/at1_ui_text.hpp',
            'native/at1_name_text.cpp', 'native/at1_name_text.hpp',
            'native/at1_story_controls.cpp', 'native/at1_story_controls.hpp',
            'tools/compile_native_text_overlay.py', 'tools/compile_native_ui_text.py',
            'tools/artonelico_resources.py', 'tools/at1_lzr.py', 'tests/native_text_overlay_test.cpp',
            'tests/native_opening_payload_test.cpp', 'tests/test_native_opening_payload.py')]
        before = {str(p.relative_to(PROJECT)): digest(p) for p in sources}
        immutable = [DELIVERY / 'opening-ru.overlay.json', DELIVERY / 'basic-ui-ru.source-bound.json',
                     PRIVATE / 'localization/retail-catalog.json',
                     CANONICAL_STORY, CANONICAL_UI, SYSTEM_UI_EDITS, FONT]
        immutable_before = {str(p): digest(p) for p in immutable}
        receipt['source_sha256'] = before
        receipt['input_sha256'] = immutable_before
        try:
            overlay = story.load_json(DELIVERY / 'opening-ru.overlay.json')
            catalog = story.load_json(PRIVATE / 'localization/retail-catalog.json')
            records = {r['id']: r for r in catalog['records']}
            self.assertEqual(len(overlay['targets']), 1405)
            noops = [k for k, t in overlay['targets'].items() if t['segments'] == records[k]['segments']]
            self.assertEqual(noops, ['Event/1.evd:dialogue/0'])
            self.assertIn('BANPRESTO', records[noops[0]]['source_text'])
            self.assertIn('GUST', records[noops[0]]['source_text'])
            compiled = out / 'opening.at1ru'
            compile_result = command([sys.executable, PROJECT / 'tools/compile_native_text_overlay.py',
                                      '--version', '3', '--source', PRIVATE / 'retail-files',
                                      '--catalog', PRIVATE / 'localization/retail-catalog.json',
                                      '--overlay', DELIVERY / 'opening-ru.overlay.json', '--output', compiled])
            payload = compiled.read_bytes()
            self.assertEqual(len(payload), 11961934)
            self.assertEqual(digest(compiled), EXPECTED_STORY)
            self.assertEqual(digest(CANONICAL_STORY), EXPECTED_STORY)
            wire_rows = package_rows(payload)
            self.assertEqual(len(wire_rows), 1404)
            self.assertEqual(len({k for k, _ in wire_rows}), 1404)
            self.assertEqual(set(k for k, _ in wire_rows), set(overlay['targets']) - set(noops))
            kinds = collections.Counter(records[k]['kind'] for k, _ in wire_rows)
            self.assertEqual(kinds, {'dialogue': 1256, 'choice': 148})
            pairs = story.font_pairs((PRIVATE / 'retail-files/SLPS_256.04').read_bytes())
            for key, replacement in wire_rows:
                # Retained authoring is never rewritten, transliterated or made
                # to fit. Only the canonical V3 lowering is allowed.
                self.assertEqual(replacement, story.lower(records[key]['segments'], overlay['targets'][key]['segments'], pairs, 3), key)
            elf = (PRIVATE / 'retail-files/SLPS_256.04').read_bytes()
            workbook_bytes, workbook_report = ui.compile_package(elf, story.load_json(DELIVERY / 'basic-ui-ru.source-bound.json'))
            self.assertEqual(len(workbook_bytes), 18372)
            self.assertEqual(hashlib.sha256(workbook_bytes).hexdigest(), EXPECTED_WORKBOOK_UI)
            self.assertEqual((workbook_report['count'], workbook_report['direct_candidates'],
                              workbook_report['deferred_templates']), (263, 262, 1))
            ui_bytes, ui_report = ui.add_viola_caption(elf, workbook_bytes)
            self.assertEqual((ui_report['count'], ui_report['direct_candidates'], ui_report['deferred_templates']), (264, 263, 1))
            ui_bytes, edits_report = ui.edit_package(elf, ui_bytes, story.load_json(SYSTEM_UI_EDITS))
            self.assertEqual(edits_report['changed_ids'], ['SLPS_256.04:ui/cstr/00937970'])
            self.assertEqual(CANONICAL_UI.stat().st_size, 18428)
            self.assertEqual(digest(CANONICAL_UI), EXPECTED_UI)
            self.assertEqual(ui_bytes, CANONICAL_UI.read_bytes())
            receipt['story'] = {'size': len(payload), 'sha256': EXPECTED_STORY, 'version': 3,
                                'authored_records': 1405, 'targets': 1404, 'dialogues': 1256, 'choices': 148,
                                'source_validated_noops': noops, 'all_emitted_editorial_bytes_match_canonical_lowering': True,
                                'compile_stdout': compile_result.stdout.strip()}
            receipt['ui'] = {'size': len(ui_bytes), 'sha256': EXPECTED_UI, 'count': 264,
                             'direct_candidates': 263, 'deferred_templates': 1,
                             'workbook_base_sha256': EXPECTED_WORKBOOK_UI,
                             'canonical_ui_recompiled_byte_identically': True}
            runtime = PROJECT / 'upstream/runtime/runtime/include'
            self.assertTrue((runtime / 'ps2/memory.hpp').is_file())
            receipt['runtime_include'] = str(runtime)
            receipt['compiler'] = {'path': str(COMPILER), 'sha256': digest(COMPILER)}
            receipt['font'] = {'file': str(FONT), 'sha256': digest(FONT), 'family': 'Rounded Mplus 1c Medium',
                               'weight': 500, 'em_height_px': 20, 'baseline_from_tile_top_px': 19, 'proportional': True}
            env = dict(os.environ)
            env['TEMP'] = env['TMP'] = winpath(out)
            env['WSLENV'] = ':'.join(filter(None, [env.get('WSLENV', ''), 'TEMP', 'TMP']))
            exe = out / 'native-opening.exe'
            build = command([COMPILER, '-std=c++20', '-O1', '-g0', '-static', '-Wall', '-Wextra', '-Wno-deprecated-declarations',
                             '-I'+winpath(PROJECT / 'native'), '-I'+winpath(runtime),
                             winpath(PROJECT / 'tests/native_opening_payload_test.cpp'),
                             winpath(PROJECT / 'native/at1_font_raster.cpp'),
                             winpath(PROJECT / 'native/at1_ui_text.cpp'),
                             winpath(PROJECT / 'native/at1_name_text.cpp'),
                             winpath(PROJECT / 'native/at1_story_controls.cpp'), '-lgdi32','-lbcrypt', '-o', winpath(exe)], env=env)
            receipt['build_stderr'] = build.stderr[-6000:]
            receipt['exe_sha256'] = digest(exe)
            exe.chmod(0o700)
            args = [winpath(CANONICAL_UI), winpath(PRIVATE / 'retail-files/SLPS_256.04'),
                    winpath(PRIVATE / 'retail-files/RPK.BIN'), winpath(FONT)]
            bad = out / 'checksum-corrupted.at1ru'
            with bad.open('xb') as f:
                f.write(payload[:-1] + bytes([payload[-1] ^ 1]))
            refused = command([exe, 'reject-checksum', winpath(bad), *args], env=env)
            receipt['negative'] = json.loads(refused.stdout.strip())
            # Save authoritative native output even when the gate fails.
            native = subprocess.run(list(map(str, [exe, 'full', winpath(compiled), *args])),
                                    capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=600, env=env)
            result_path.write_text(native.stdout + native.stderr, encoding='utf-8')
            receipt['native_exit_code'] = native.returncode
            receipt['cases'] = [json.loads(line) for line in native.stdout.splitlines() if line.startswith('{')]
            self.assertEqual(native.returncode, 0, native.stdout + native.stderr)
            self.assertIn('FULL_OPENING_NATIVE_WINDOWS_GATE PASS', native.stdout)
            self.assertEqual(len(receipt['cases']), 4)
            receipt['pass'] = True
        except BaseException as exc:
            receipt['error'] = str(exc)
            raise
        finally:
            after = {str(p.relative_to(PROJECT)): digest(p) for p in sources}
            immutable_after = {str(p): digest(p) for p in immutable}
            receipt['sources_stable_during_gate'] = before == after
            receipt['inputs_preserved'] = immutable_before == immutable_after
            if before != after or immutable_before != immutable_after:
                receipt['pass'] = False
                receipt['changed_during_run'] = {k: {'before': v, 'after': after[k]} for k, v in before.items() if v != after[k]}
            (out / 'receipt.json').write_text(json.dumps(receipt, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')
        self.assertTrue(receipt['sources_stable_during_gate'], 'production/test source changed during native gate')
        self.assertTrue(receipt['inputs_preserved'], 'retained inputs changed')


if __name__ == '__main__':
    unittest.main(verbosity=2)
