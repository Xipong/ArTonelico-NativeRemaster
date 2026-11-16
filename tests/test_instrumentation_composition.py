"""Fresh exact-retail source composition only; no native compiler, game or GPU."""
from __future__ import annotations
import hashlib
import importlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import pytest

ROOT = Path(__file__).resolve().parents[1]
PRIVATE = Path(os.environ.get('AT1_PRIVATE_ROOT', '/home/xipong/agent-work-main/builds/ArTonelicoNative/private'))
MODES = ('text', 'fastboot', 'widescreen', 'dialogue_pointer', 'pointer',
         'recipe_pointer', 'battle_pointer', 'ui_text', 'name_text', 'resource', 'audio')


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


@pytest.fixture(scope='session')
def composed():
    if not os.environ.get('AGENT_OBJ_DIR') or not os.environ.get('AGENT_OUT_DIR'):
        pytest.fail('run through agent-storage; owned output required')
    portable = os.environ.get('AT1_AOT_RECEIPT')
    if portable:
        receipt_path = Path(portable)
        aot = json.loads(receipt_path.read_text())
        assert aot['status'] == 'passed', 'portable AOT generation was not validated'
        elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
        for name, digest in aot['sources'].items():
            assert sha(ROOT / name) == digest, 'translator input changed: ' + name
        prior = {'translator': {'path': str(receipt_path.parent / 'eerecomp'),
                                'sha256': aot['eerecomp_sha256']},
                 'elf_sha256': aot['elf_sha256'], 'bootstrap_entries': aot['bootstrap_entries']}
    else:
        frozen = PRIVATE/'native-windows/retail-2f0a3fe2-native-remaster-v16i/build-receipt.json'
        elf = PRIVATE/'retail-files/SLPS_256.04'
        if not frozen.is_file() or not elf.is_file():
            pytest.skip('verified portable AOT receipt or private translator/retail ELF unavailable')
        prior = json.loads(frozen.read_text())
    translator = Path(prior['translator']['path'])
    if not translator.is_file():
        pytest.skip('proven existing translator unavailable')
    assert sha(translator) == prior['translator']['sha256']
    assert sha(elf) == prior['elf_sha256']
    sys.path.insert(0, str(ROOT/'tools'))
    modules = {mode: importlib.import_module('instrument_'+mode+'_units') for mode in MODES}
    stems = ('at1_text', 'at1_ui_text', 'at1_system_menu', 'at1_name_text', 'at1_input_prompts', 'at1_story_controls',
             'at1_font', 'at1_fastboot', 'at1_widescreen', 'at1_pointer', 'at1_crafting_pointer',
             'at1_dialogue_pointer', 'at1_desktop_pointer', 'at1_recipe_pointer', 'at1_battle_pointer', 'at1_native_')
    bound = [Path(module.__file__) for module in modules.values()] + [
        p for p in (ROOT/'native').glob('*') if p.name.startswith(stems)]
    before = {str(p.relative_to(ROOT)): sha(p) for p in bound if p.is_file()}
    obj = Path(tempfile.mkdtemp(prefix='composition-',dir=os.environ['AGENT_OBJ_DIR']))
    out = Path(os.environ['AGENT_OUT_DIR'])
    report = {'scope': 'fresh raw translation + eleven production source transforms; no native/game/GPU',
              'translator': prior['translator'], 'elf_sha256': sha(elf), 'stages': [],
              'source_before': before}
    stage = obj/'composition-raw'
    stage.mkdir()
    entries = stage/'bootstrap-entries.txt'
    entries.write_text(''.join(f'{int(value, 16):x}\n' for value in prior['bootstrap_entries'].values()))
    command = [str(translator), str(elf), '--entries', str(entries), '--out', str(stage)]
    p = subprocess.run(command, capture_output=True, text=True, timeout=120)
    assert p.returncode == 0, p.stdout+p.stderr
    report['translation'] = {'status': 'PASS', 'command': command}
    receipts, stages = {}, {'raw': stage}
    try:
        for mode, module in modules.items():
            destination = obj/('composition-'+mode)
            if mode in ('text', 'widescreen', 'ui_text', 'name_text', 'audio'):
                receipt = module.instrument(stage, destination, elf, module.snapshot(stage, elf))
            else:
                options = {'desktop_modal': True} if mode in ('pointer', 'recipe_pointer') else {}
                receipt = module.instrument(stage, destination, elf, **options)
            # Every stage is an authenticated fresh copy; the next stage may not
            # hide a lost callback behind a stale sidecar.
            receipts[mode] = receipt
            stages[mode] = destination
            report['stages'].append({'stage': mode, 'status': 'PASS',
                                     'receipt_sha256': hashlib.sha256(json.dumps(receipt, sort_keys=True).encode()).hexdigest()})
            print(mode+' PASS', flush=True)
            stage = destination
        after = {name: sha(ROOT/name) for name in before}
        report['source_unchanged'] = before == after
        assert before == after, 'canonical source changed during composition; source-only snapshot must be rerun'
        yield modules, receipts, stages, report
    finally:
        (out/'instrumentation-composition.json').write_text(json.dumps(report, indent=2)+'\n')


def test_current_eleven_stage_pipeline_preserves_real_callbacks(composed):
    modules, receipts, stages, report = composed
    final = {p.name: p.read_text() for p in stages['audio'].glob('unit_*.cpp')}
    text = modules['text']
    assert len(receipts['text']['hooks']) == 9
    assert len(set(receipts['text']['hooks'].values())) == 5
    assert receipts['text']['hooks']['001401E0'] == 'unit_0010.cpp'
    expected = ('L_001401E0:\n'
                '    if (ps2::at1_text::observe(c, 0x001401E0u)) return;\n'
                '    ps2::at1_desktop_pointer::session().before_draw(c, '
                'std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n'
                '    c.r[4].d[0] = c.r[22].d[0] + 0ull;\n')
    assert final['unit_0010.cpp'].count(expected) == 1
    report['final_1401e0_order'] = expected
    for pc, owner in receipts['text']['hooks'].items():
        assert final[owner].count(f'    if (ps2::at1_text::observe(c, 0x{pc}u)) return;\n') == 1
    ui = modules['ui_text']
    for pc, owner in receipts['ui_text']['hooks'].items():
        label = f'L_{pc}:\n'
        tail = final[owner].split(label, 1)[1]
        ui_call = f'    if (ps2::at1_ui_text::observe(c, 0x{pc}u)) return;\n'
        prompt_call = f'    if (ps2::at1_input_prompts::observe(c, 0x{pc}u)) return;\n'
        if int(pc, 16) in (0x13233c, 0x132af0):
            prompt_call = (f'    if (ps2::at1_input_prompts::observe(c, 0x{pc}u, '
                           f'ps2::at1_ui_text::prompt_source_identity(c, 0x{pc}u))) return;\n')
            assert tail.startswith(ui_call+prompt_call)
        elif int(pc, 16) in (0x1324fc, 0x132e34):
            assert tail.startswith(prompt_call+ui_call)
        else:
            assert tail.startswith(ui_call)
    for pc, owner in receipts['ui_text']['prompt_hooks'].items():
        assert final[owner].count(f'L_{pc}:\n    if (ps2::at1_input_prompts::observe(c, 0x{pc}u)) return;\n') == 1
    assert set(receipts['ui_text']['module_sources']) == {
        'native/at1_ui_text.cpp', 'native/at1_ui_text.hpp',
        'native/at1_input_prompts.cpp', 'native/at1_input_prompts.hpp',
        'native/at1_system_menu.cpp', 'native/at1_system_menu.hpp'}
    system = receipts['ui_text']['system_widgets']
    assert system['entry'] == '002CD860' and system['unit'] == 'unit_0073.cpp'
    assert final[system['unit']].count(
        'L_002CD860:\n    if (ps2::at1_system_menu::prepare(c, at1_system_menu_binding)) return;\n') == 1
    battle = modules['battle_pointer']
    for name, sites in battle.SITES.items():
        for pc, seam in sites:
            call = f'    {battle.SESSION}::notify(c, {battle.SESSION}::Seam::{seam});\n'
            assert final[name].count(f'L_{pc:08X}:\n'+call) == 1
    assert final['unit_0007.cpp'].count('ps2::at1_battle_pointer::scoped_read(c, ps2::at1_desktop_pointer::session().selector_pressed(') == 1
    for pc, owner in receipts['name_text']['hooks'].items():
        assert f'L_{pc}:\n    if (ps2::at1_name_text::' in final[owner]
    report['actual_text_ui_prompt_battle_name_callbacks'] = 'PASS'
    assert final['unit_0000.cpp'].count('session().prepare(c)') == 1
    assert final['unit_0000.cpp'].count('session().finish(c)') == 1
    for pc, hook in receipts['audio']['hooks'].items():
        assert final[hook['file']].count(f'L_{pc}:\n    ps2::at1_native_music::observe(c, 0x{pc}u);\n') == 1
    assert len(receipts['audio']['hooks']) == 24
    report['status'] = 'PASS'


def test_new_text_dialogue_inverse_keeps_complete_pins(composed):
    modules, _, stages, report = composed
    dialogue, recipe = modules['dialogue_pointer'], modules['recipe_pointer']
    name = 'unit_0010.cpp'
    upstream = (stages['widescreen']/name).read_text()
    current = (stages['pointer']/name).read_text()
    # New text-only input and redirected dialogue both reconstruct the pinned
    # original unit. A foreign edit outside the seam still fails closed.
    original = (stages['raw']/name).read_text()
    assert dialogue.original_unit(name, upstream) == original
    assert recipe.desktop_original(name, current) == original
    for bad in (upstream+'// foreign\n', upstream.replace('0x001401E0u', '0x001401E4u'),
                upstream.replace('return;\n', 'return;\n    foreign(c);\n', 1)):
        with pytest.raises(ValueError, match='drift'):
            dialogue.transform_unit(name, bad)
    for bad in (current+'// foreign\n', current.replace('.before_draw(c, ', '.after_draw(c, ', 1)):
        with pytest.raises(ValueError, match='drift'):
            recipe.desktop_original(name, bad)
    report['complete_pin_and_inverse_refusals'] = 'PASS'
