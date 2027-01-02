"""Full retained RU opening and UI, actual no-window Windows acceptance.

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
from native_ui_text_build import ui_text_sources
PRIVATE = private_path('')
DELIVERY = PRIVATE / 'localization/ru-opening/delivery' if PRIVATE else None
CANONICAL_UI = PROJECT / 'localization/ru-opening/basic-ui.at1ui'
CANONICAL_STORY = PROJECT / 'localization/ru-opening/opening.at1ru'
EXPECTED_STORY = '7a79bf62c92ad0671e7d0be70da471f2635e815420635f55d8c00a49b0c32c0a'
EXPECTED_WORKBOOK_UI = 'ae26b10c8e7a14a1ed1d0455a112f19d50d963eb3a4efe80d5932febf6b9a43e'
EXPECTED_UI = '06bff585a53811804ddf48f031dafc9a9d25f8195d5a5631a9e15de93c2590a6'
SYSTEM_UI_EDITS = PROJECT/'config/ru-system-ui-edits.json'
FONT = PROJECT / 'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf'
sys.path.insert(0, str(PROJECT / 'tools'))
from windows_toolchain import DEFAULT_CXX, windows_env, winpath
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


from export_native_text_edits import story_rows


class NativeOpeningPayloadTests(unittest.TestCase):
    def test_full_campaign_shared_pool_windows(self):
        # Compile from the current authored sources, not a retained opening
        # package, a truncated prefix or a synthetic replacement catalog.
        if PRIVATE is None or not all((PRIVATE/'retail-files'/name).is_file()
                                     for name in ('SLPS_256.04', 'RPK.BIN')):
            self.skipTest('explicit AT1_PRIVATE_ROOT with retail sources required')
        if not COMPILER.is_file():
            self.skipTest('Windows compiler required through WINDOWS_CXX, AT1_WINDOWS_CXX or AT1_SDK_ROOT')
        self.assertIn('AGENT_OUT_DIR', os.environ, 'run through agent-storage')
        out = Path(os.environ['AGENT_OUT_DIR'])/'campaign-shared-pool'
        out.mkdir(exist_ok=False)
        source = PRIVATE/'retail-files'
        authored = PROJECT/'localization/ru-campaign'
        compiled = command([sys.executable, PROJECT/'tools/compile_campaign_targets.py',
                            '--source', source, '--targets', authored, '--out', out])
        report = json.loads(compiled.stdout)
        story_path, ui_path = out/'story.at1ru', out/'ui.at1ui'
        wire = ui_path.read_bytes()
        self.assertEqual(hashlib.sha256(wire).hexdigest(), report['ui_sha256'])
        self.assertEqual(digest(story_path), report['story_sha256'])
        rows, = struct.unpack_from('<I', wire, 40)
        self.assertGreater(rows, 8192, 'exercise the campaign beyond the historical limit')
        self.assertEqual(rows, report['ui_rows'])
        ids, templates, pos = set(), 0, 44
        for _ in range(rows):
            offset, ns, nt, flags = struct.unpack_from('<4I', wire, pos)
            key = f'SLPS_256.04:ui/cstr/{offset:08x}'
            self.assertNotIn(key, ids)
            ids.add(key)
            templates += bool(flags)
            pos += 16 + ns + nt
        self.assertEqual(pos, len(wire))
        authored_ids = set(ui.load_json(authored/'ui.targets.json')['targets'])
        self.assertLessEqual(authored_ids, ids)
        self.assertEqual(len(ids), rows)
        elf = (source/'SLPS_256.04').read_bytes()
        unchanged, _ = ui.edit_package(elf, wire, {
            'base_sha256': report['ui_sha256'], 'targets': {}})
        self.assertEqual(unchanged, wire, 'full campaign no-op editing must preserve every wire row')
        counts = collections.Counter(is_choice for _, _, _, is_choice in story_rows(story_path.read_bytes()))
        runtime = PROJECT/'upstream/runtime/runtime/include'
        env = windows_env(out)
        exe = out/'native-campaign-pool.exe'
        command([COMPILER, '-std=c++20', '-O1', '-g0', '-static', '-Wall', '-Wextra',
                 '-Wno-deprecated-declarations', '-I'+winpath(PROJECT/'native'), '-I'+winpath(runtime), '-I'+winpath(runtime.parents[1] / 'core/runtime/include'),
                 winpath(PROJECT/'tests/native_opening_payload_test.cpp'),
                 winpath(PROJECT/'native/at1_font_raster.cpp'),
                 *(winpath(p) for p in ui_text_sources(PROJECT)),
                 winpath(PROJECT/'native/at1_name_text.cpp'), winpath(PROJECT/'native/at1_story_controls.cpp'),
                 '-lgdi32', '-lbcrypt', '-o', winpath(exe)], env=env)
        exe.chmod(0o700)
        native = subprocess.run(list(map(str, [exe, 'campaign-pool', winpath(story_path), winpath(ui_path),
                                winpath(source/'SLPS_256.04'), winpath(source/'RPK.BIN'), winpath(FONT),
                                counts[False], counts[True], rows, templates, winpath(PROJECT/'Japanese.at1pack')])), cwd=out,
                                capture_output=True, text=True, encoding='utf-8', errors='replace',
                                timeout=600, env=env)
        (out/'native-result.txt').write_text(native.stdout + native.stderr, encoding='utf-8')
        self.assertEqual(native.returncode, 0, native.stdout + native.stderr)
        cases = [json.loads(line) for line in native.stdout.splitlines() if line.startswith('{')]
        stock = {case['index']: bytes.fromhex(case['hex']).decode('cp932')
                 for case in cases if case['case'] == 'japanese_crystal'}
        self.assertEqual(stock, {319: '【赤魔法用】CR赤魔法のＧＤを３０下げる。',
                                 339: '【青魔法用】CR青魔法の効果を２００％増加。'})
        pairs = ui.font_pairs(elf)
        for text in stock.values():
            # The stock detail card has seven full-width cells per row, three rows.
            self.assertLessEqual(sum((len(line)+6)//7 for line in text.split('CR')), 3)
            self.assertTrue(all(c.encode('cp932') in pairs for c in text.replace('CR', '')))
        pools = [case for case in cases if case['case'] == 'campaign_shared_pool']
        self.assertEqual(len(pools), 1)
        pool = pools[0]
        self.assertEqual((pool['ui_rows'], pool['direct_rows'], pool['templates']),
                         (rows, rows-templates, templates))
        self.assertEqual(pool['flow_bytes'], 8*4096)
        self.assertEqual(pool['name_bytes'], 0)
        self.assertEqual(pool['dialogue_scratch_bytes'], 5*4112)
        components = ('story_bytes', 'static_ui_bytes', 'help_bytes', 'flow_bytes',
                      'name_bytes', 'alignment_bytes', 'dialogue_scratch_bytes')
        self.assertEqual(pool['allocated_bytes'], sum(pool[key] for key in components))
        self.assertEqual(pool['remaining_bytes'], (4 << 20) - pool['allocated_bytes'])
        self.assertGreaterEqual(pool['remaining_bytes'], 0)
        self.assertEqual(pool['heap_allocations'], 1)
        self.assertTrue(pool['all_ui_rows_read_back'])
        self.assertTrue(pool['budget_refusal_without_mutation'])
        self.assertTrue(pool['controlled_heap'])
        (out/'receipt.json').write_text(json.dumps({
            'compiler_report': report, 'ui_package_bytes': len(wire), 'pool': pool,
            'scope': 'full authored story/UI, production Windows font and cold text admission; controlled guest allocator, not a game boot',
        }, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')
        print(json.dumps(pool, sort_keys=True))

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
            'upstream/runtime/core/runtime/include/ps2/file_bytes.hpp',
            'native/at1_font_raster.cpp', 'native/at1_font_raster.hpp',
            'native/at1_ui_text.cpp', 'native/at1_ui_text.hpp',
            'native/at1_name_text.cpp', 'native/at1_name_text.hpp',
            'native/at1_story_controls.cpp', 'native/at1_story_controls.hpp',
            'tools/compile_native_text_overlay.py', 'tools/compile_native_ui_text.py',
            'tools/artonelico_resources.py', 'tools/at1_lzr.py', 'tools/game_source_bindings.py',
            'tests/native_text_overlay_test.cpp',
            'tests/native_opening_payload_test.cpp', 'tests/test_native_opening_payload.py')]
        sources.extend(sorted((PROJECT / 'native/ui/text').glob('*.[ch]pp')))
        sources.append(PROJECT / 'tests/native_ui_text_build.py')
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
                                      '--source', PRIVATE / 'retail-files',
                                      '--catalog', PRIVATE / 'localization/retail-catalog.json',
                                      '--overlay', DELIVERY / 'opening-ru.overlay.json', '--output', compiled])
            payload = compiled.read_bytes()
            self.assertEqual(len(payload), 358014)
            self.assertEqual(digest(compiled), EXPECTED_STORY)
            self.assertEqual(digest(CANONICAL_STORY), EXPECTED_STORY)
            wire_rows = [(key, target) for key, _, target, _ in story_rows(payload)]
            self.assertEqual(len(wire_rows), 1404)
            self.assertEqual(len({k for k, _ in wire_rows}), 1404)
            self.assertEqual(set(k for k, _ in wire_rows), set(overlay['targets']) - set(noops))
            kinds = collections.Counter(records[k]['kind'] for k, _ in wire_rows)
            self.assertEqual(kinds, {'dialogue': 1256, 'choice': 148})
            pairs = story.font_pairs((PRIVATE / 'retail-files/SLPS_256.04').read_bytes())
            for key, replacement in wire_rows:
                # Retained authoring is never rewritten, transliterated or made
                # to fit. Only the canonical V3 lowering is allowed.
                self.assertEqual(replacement, story.lower(records[key]['segments'], overlay['targets'][key]['segments'], pairs), key)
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
            self.assertEqual(CANONICAL_UI.stat().st_size, 18430)
            self.assertEqual(digest(CANONICAL_UI), EXPECTED_UI)
            self.assertEqual(ui_bytes, CANONICAL_UI.read_bytes())
            receipt['story'] = {'size': len(payload), 'sha256': EXPECTED_STORY, 'version': 4,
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
            env = windows_env(out)
            exe = out / 'native-opening.exe'
            build = command([COMPILER, '-std=c++20', '-O1', '-g0', '-static', '-Wall', '-Wextra', '-Wno-deprecated-declarations',
                             '-I'+winpath(PROJECT / 'native'), '-I'+winpath(runtime), '-I'+winpath(runtime.parents[1] / 'core/runtime/include'),
                             winpath(PROJECT / 'tests/native_opening_payload_test.cpp'),
                             winpath(PROJECT / 'native/at1_font_raster.cpp'),
                             *(winpath(source) for source in ui_text_sources(PROJECT)),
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
