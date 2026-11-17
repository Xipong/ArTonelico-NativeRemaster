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
         'recipe_pointer', 'menu_keyboard', 'battle_pointer', 'ui_text', 'name_text', 'resource', 'audio', 'texture_label')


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
        frozen = PRIVATE/'native-windows/native-first-base-0f24fe2/build-receipt.json'
        if not frozen.is_file():
            frozen = PRIVATE/'native-windows/retail-2f0a3fe2-native-remaster-v16i/build-receipt.json'
        elf = ROOT/'game-data/boot.elf'
        if not elf.is_file():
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
    build = importlib.import_module('build_windows')
    seeds = build.bootstrap_entries(elf)
    assert {name: hex(value) for name, value in seeds.items()} == prior['bootstrap_entries']
    modules = {mode: importlib.import_module('instrument_'+mode+'_units') for mode in MODES}
    stems = ('at1_text', 'at1_ui_text', 'at1_system_menu', 'at1_name_text', 'at1_input_prompts', 'at1_story_controls',
             'at1_texture_labels', 'at1_font', 'at1_fastboot', 'at1_widescreen', 'at1_pointer', 'at1_crafting_pointer',
             'at1_dialogue_pointer', 'at1_desktop_pointer', 'at1_recipe_pointer', 'at1_battle_pointer', 'at1_native_')
    bound = [Path(module.__file__) for module in modules.values()] + [
        p for p in (ROOT/'native').glob('*') if p.name.startswith(stems)]
    before = {str(p.relative_to(ROOT)): sha(p) for p in bound if p.is_file()}
    obj = Path(tempfile.mkdtemp(prefix='composition-',dir=os.environ['AGENT_OBJ_DIR']))
    out = Path(os.environ['AGENT_OUT_DIR'])
    report = {'scope': 'fresh raw translation + production source transforms; no native/game/GPU',
              'translator': prior['translator'], 'elf_sha256': sha(elf), 'stages': [],
              'bootstrap_entries': {name: hex(value) for name, value in seeds.items()},
              'source_before': before}
    stage = obj/'composition-raw'
    stage.mkdir()
    entries = stage/'bootstrap-entries.txt'
    entries.write_text(''.join(f'{value:x}\n' for value in seeds.values()))
    command = [str(translator), str(elf), '--entries', str(entries), '--out', str(stage)]
    p = subprocess.run(command, capture_output=True, text=True, timeout=120)
    assert p.returncode == 0, p.stdout+p.stderr
    report['translation'] = {'status': 'PASS', 'command': command,
                             'stdout': p.stdout, 'stderr': p.stderr}
    receipts, stages = {}, {'raw': stage}
    try:
        for mode, module in modules.items():
            destination = obj/('composition-'+mode)
            if mode in ('text', 'widescreen', 'ui_text', 'name_text', 'audio', 'texture_label'):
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


def test_current_twelve_stage_pipeline_preserves_real_callbacks(composed):
    modules, receipts, stages, report = composed
    final = {p.name: p.read_text() for p in stages['texture_label'].glob('unit_*.cpp')}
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
        'native/at1_system_menu.cpp', 'native/at1_system_menu.hpp', 'native/at1_native_ui.hpp', 'native/at1_text_layout.hpp'}
    assert final['unit_0005.cpp'].count('L_001163E4:\n' + ui.native_list_insertion()) == 1
    system = receipts['ui_text']['system_widgets']
    assert system['entry'] == '002CD860' and system['unit'] == 'unit_0073.cpp'
    assert final[system['unit']].count(
        'L_002CD860:\n'
        '    if (ps2::at1_system_menu::prepare_page(c, at1_system_menu_binding, at1_system_page_binding)) return;\n'
        '    if (ps2::at1_system_menu::prepare(c, at1_system_menu_binding)) return;\n') == 1
    for call in ui.page_insertions(ui.load_profile()).values():
        assert final[system['unit']].count(call) == 1
    assert final[system['unit']].count(
        'ps2::at1_system_menu::release_page(c, at1_system_page_binding); ') == 1
    battle = modules['battle_pointer']
    for name, sites in battle.SITES.items():
        for pc, seam in sites:
            call = f'    {battle.SESSION}::notify(c, {battle.SESSION}::Seam::{seam});\n'
            prior = '    ps2::at1_scene_capture::sprite_end(c);\n' if (name, pc) == ('unit_000A.cpp', 0x128728) else ''
            assert final[name].count(f'L_{pc:08X}:\n'+prior+call) == 1
    assert final['unit_0007.cpp'].count('ps2::at1_battle_pointer::scoped_read(c, ps2::at1_desktop_pointer::session().selector_pressed(') == 1
    for pc, owner in receipts['name_text']['hooks'].items():
        assert f'L_{pc}:\n    if (ps2::at1_name_text::' in final[owner]
    report['actual_text_ui_prompt_battle_name_callbacks'] = 'PASS'
    assert final['unit_0000.cpp'].count('session().prepare(c)') == 1
    assert final['unit_0000.cpp'].count('session().finish(c)') == 1
    assert final['unit_0000.cpp'].count('L_001037F0:\n'
        '    if (ps2::at1_native_lzr::decode_tokens(c)) { goto L_001039AC; }\n') == 1
    resource = modules['resource']
    expected_resource_hooks = {'00102298', '0010243C', '001037F0', '0010694C', '00126790',
        '00125C00', '001DB6E8', '00127F08', '00128728', '001B248C', '001B24B0', '003D5BB8'}
    expected_resource_hooks.update(f'{pc:08X}' for pc in resource.SCENE_QUERIES)
    expected_resource_hooks.update(f'{pc:08X}' for pc in resource.STRLEN_LOOPS)
    expected_resource_hooks.update(f'{pc:08X}' for rows in resource.model_resource.SITES.values() for pc in rows)
    assert set(receipts['resource']['hooks']) == expected_resource_hooks
    audio = modules['audio']
    shared = {0x3AA378, 0x3AA4A8, 0x3AA3AC, 0x3A7968}
    for pc in audio.HOOKS:
        key = f'{pc:08X}'
        hook = receipts['audio']['hooks'][key]
        prior = (f'    if (ps2::at1_native_music::loop_capture_enabled) ps2::at1_native_music::loop_capture_observe(c, 0x{key}u);\n'
                 f'    ps2::at1_native_music::replacement_observe(c, 0x{key}u);\n') if pc in shared else ''
        call = f'    ps2::at1_native_music::observe(c, 0x{key}u);\n'
        assert final[hook['file']].count(f'L_{key}:\n'+prior+call) == 1
    for pc, (owner, *_) in (audio.REPLACEMENT_HOOKS | audio.LOOP_HOOKS).items():
        key = f'{pc:08X}'
        prior = (f'    if (ps2::at1_native_music::loop_capture_enabled) ps2::at1_native_music::loop_capture_observe(c, 0x{key}u);\n'
                 if pc in audio.LOOP_HOOKS or pc in (0x3A1608, 0x399688) else '')
        call = f'    ps2::at1_native_music::replacement_observe(c, 0x{key}u);\n'
        assert final[owner].count(f'L_{key}:\n'+prior+call) == 1
    decoders = {0x3BFEB8: 'decode_adx_pair', 0x3BFE58: 'decode_adx_mono_block',
                0x3C04E8: 'decode_adx_stereo_pair', 0x3C0418: 'decode_adx_stereo_block'}
    for pc, method in decoders.items():
        key = f'{pc:08X}'
        owner = receipts['audio']['hooks'][key]['file']
        assert final[owner].count(f'L_{key}:\n    if (ps2::at1_native_music::{method}(c)) goto ') == 1
    assert set(receipts['audio']['hooks']) == {f'{pc:08X}' for pc in
        audio.HOOKS.keys() | audio.REPLACEMENT_HOOKS.keys() | audio.LOOP_HOOKS.keys() | decoders.keys()}
    labels = modules['texture_label']
    assert set(receipts['texture_label']['module_sources']) == {
        'native/at1_texture_labels.cpp', 'native/at1_texture_labels.hpp', 'native/at1_native_ui.hpp',
        'native/at1_native_packets.hpp', 'native/at1_battle_names.hpp', 'native/at1_battle_commands.hpp',
        'native/at1_rodin_pc_font.hpp'}
    assert receipts['texture_label']['input']['files'] == {
        p.name: sha(p) for p in stages['audio'].iterdir()}
    assert final['unit_0005.cpp'].count('L_00116690:\n' + labels.CENTER_INSERTION) == 1
    assert final['unit_0006.cpp'].count(labels.ENTRY + labels.INSERTION) == 1
    report['status'] = 'PASS'


def test_resource_sprite_capture_authenticates_complete_battle_predecessor(composed):
    modules, _, stages, _ = composed
    resource, battle = modules['resource'], modules['battle_pointer']
    name = 'unit_000A.cpp'
    source = (stages['battle_pointer']/name).read_text()
    captured = resource.instrument_sprite_capture(source, name)
    assert resource.inverse_sprite_capture(captured) == source
    assert captured == (stages['resource']/name).read_text()
    assert captured.count(f'{battle.SESSION}::Seam::body_drawn') == 1
    for bad in (source + '// foreign complete predecessor edit\n',
                source.replace('::Seam::body_drawn', '::Seam::target_draw_end', 1),
                source.replace(battle.INCLUDE, '', 1)):
        with pytest.raises(ValueError, match='drift'):
            resource.instrument_sprite_capture(bad, name)


def test_label_packet_preserves_current_ui_and_wide_producers(composed):
    modules, _, stages, _ = composed
    labels, ui = modules['texture_label'], modules['ui_text']
    name = 'unit_0005.cpp'
    source = (stages['audio']/name).read_text()
    transformed = labels.instrument_packet(source)
    assert transformed.replace(labels.PACKET_INSERTION, '', 1) == source
    assert transformed.count(ui.root_sprite_insertion()) == 1
    assert labels.sha(labels.packet_validation_body(source).encode()) == '1df2930d27dea03904d84656ae2de88a3a51adc32f9f6ccece6c31406ef61e4d'
    for bad in (source.replace(ui.root_sprite_insertion(), '', 1),
                source.replace('.party_panel_xyz(c, c.r[17]', '.party_panel_xyz(c, c.r[16]', 1)):
        assert bad != source
        with pytest.raises(ValueError, match='drift'):
            labels.instrument_packet(bad)
    flush = (stages['audio']/'unit_0001.cpp').read_text()
    captured = labels.instrument_flush(flush)
    assert captured == (stages['texture_label']/'unit_0001.cpp').read_text()
    assert captured.removeprefix('#include "at1_native_packets.hpp"\n').replace(labels.FLUSH_INSERTION, '') == flush
    for call in ('flush_begin', 'flush_complete'):
        assert captured.count(f'ps2::at1_hse_dma_hooks::{call}(c);') == 1
    with pytest.raises(ValueError, match='drift'):
        labels.instrument_flush(flush.replace('::flush_complete(c);', '::flush_begin(c);', 1))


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


def test_page_full_pins_authenticate_composed_selector_without_dropping_hooks(composed):
    modules, receipts, stages, report = composed
    ui, battle = modules['ui_text'], modules['battle_pointer']
    profile = ui.load_profile()
    owners = {f"unit_{span['unit']}.cpp" for span in profile.menu_evidence['source_spans']
              if span['name'] in ui.PAGE_BODY_NAMES}
    owners.add('unit_0008.cpp')  # The current System meter's nine-slice dispatcher.
    name = 'unit_0007.cpp'
    raw = (stages['raw']/name).read_text()
    # Both optional paths are production inputs: text/UI alone, desktop before
    # battle, and desktop+battle. The raw+battle path uses the same exact owner.
    variants = {stage: (stages[stage]/name).read_text()
                for stage in ('raw', 'text', 'pointer', 'recipe_pointer', 'battle_pointer')}
    variants['raw_battle'] = battle.transform_unit(name, raw)
    sources = {owner: (stages['raw']/owner).read_text() for owner in owners}
    for stage, selector in variants.items():
        ui.validate_page_aot(profile, {**sources, name: selector})
        assert ui.page_selector_original(selector) == raw
    for stage in ('pointer', 'battle_pointer', 'raw_battle'):
        selector = variants[stage]
        for bad in (selector+'// foreign edit outside all page spans\n',
                    selector.replace('5584u', '5580u', 1),
                    selector.replace('    c.budget -= 4;\n', '    foreign(c);\n    c.budget -= 4;\n', 1),
                    selector.replace('#include ', '// removed include ', 1)):
            with pytest.raises(ValueError, match='complete AOT body drift'):
                ui.validate_page_aot(profile, {**sources, name: bad})
    # UI only changes its three owning units. Authentication is a read-only view,
    # not a rewrite that could silently erase pointer/battle callbacks.
    before, after = receipts['ui_text']['input']['files'], receipts['ui_text']['files']
    assert {owner for owner in before if before[owner] != after[owner]} == {
        'unit_0005.cpp', 'unit_000C.cpp', 'unit_0073.cpp'}
    assert (stages['ui_text']/name).read_text() == variants['battle_pointer']
    report['page_full_pin_composition_and_foreign_edit_refusals'] = 'PASS'


def test_page_glyph_pins_authenticate_wide_predecessor_without_rewriting_output(composed):
    modules, receipts, stages, report = composed
    ui = modules['ui_text']
    profile = ui.load_profile()
    owners = {f"unit_{span['unit']}.cpp" for span in profile.menu_evidence['source_spans']
              if span['name'] in ui.PAGE_BODY_NAMES}
    owners.add('unit_0008.cpp')  # The current System meter's nine-slice dispatcher.
    sources = {owner: (stages['raw']/owner).read_text() for owner in owners}
    name = 'unit_000C.cpp'
    predecessor = (stages['fastboot']/name).read_text()
    for stage in ('raw', 'text', 'fastboot', 'widescreen', 'recipe_pointer', 'battle_pointer'):
        source = (stages[stage]/name).read_text()
        ui.validate_page_aot(profile, {**sources, name: source})
        if stage in ('widescreen', 'recipe_pointer', 'battle_pointer'):
            assert ui.page_glyph_original(source) == predecessor
    wide_source = (stages['battle_pointer']/name).read_text()
    seam = 'text_xyz(c.r[14].d[0])'
    assert seam in wide_source
    text_pc = next(pc for pc, owner in receipts['text']['hooks'].items() if owner == name)
    observer = f'ps2::at1_text::observe(c, 0x{text_pc}u)'
    assert wide_source.count(observer) == 1
    for bad in (
            wide_source.replace(seam, 'text_xyz(c.r[15].d[0])', 1),
            wide_source.replace(observer, observer.replace('observe', 'foreign'), 1),
            wide_source + '// foreign predecessor edit outside glyph body\n',
            wide_source.replace(modules['widescreen'].INCLUDE, '', 1)):
        with pytest.raises(ValueError, match='System glyph'):
            ui.page_glyph_original(bad)
        with pytest.raises(ValueError, match='complete AOT body drift: glyph_packet'):
            ui.validate_page_aot(profile, {**sources, name: bad})
    # Authentication must leave both source XYZ rewrites in the emitted UI unit.
    ui_source = (stages['ui_text']/name).read_text()
    assert ui_source.count(seam) == wide_source.count(seam)
    assert (stages['battle_pointer']/name).read_text() == wide_source
    report['page_glyph_wide_predecessor_and_foreign_edit_refusals'] = 'PASS'


def test_name_stage_authenticates_ui_list_and_complete_predecessor(composed, tmp_path):
    modules, receipts, stages, report = composed
    ui, names = modules['ui_text'], modules['name_text']
    elf = Path(os.environ.get('AT1_ELF', ROOT/'game-data/boot.elf'))
    source = tmp_path/'ui-name-input'
    source.mkdir()
    for name in ('units.hpp', 'unit_0005.cpp', 'unit_000C.cpp'):
        (source/name).write_bytes((stages['ui_text']/name).read_bytes())
    unit = source/'unit_0005.cpp'
    original = unit.read_text()
    for stage in ('raw', 'text', 'widescreen', 'recipe_pointer', 'battle_pointer'):
        assert names.reviewed_predecessor((stages[stage]/unit.name).read_text())
    row_hook = 'ps2::at1_recipe_pointer::Seam::row_rendered'
    target_hook = 'items_target_observe(c, 0x11715cu'
    assert original.count(row_hook) == original.count(target_hook) == 1
    binding = names.snapshot(source, elf)
    destination = tmp_path/'name-output'
    names.instrument(source, destination, elf, binding)
    assert (destination/unit.name).read_bytes() == (stages['name_text']/unit.name).read_bytes()
    assert unit.read_text() == original
    resume = receipts['ui_text']['system_page']['binding']['native_list_resume']
    field = f'.native_list_resume = {resume}u'
    branch = 'if (native == 2) goto L_00116404;'
    assert original.count(field) == original.count(branch) == 1
    for index, bad in enumerate((
            original.replace(field, f'.native_list_resume = {resume + 4}u', 1),
            original.replace(branch, 'if (native == 2) goto L_00116408;', 1),
            original + '// foreign complete predecessor edit\n',
            original.replace(row_hook, row_hook.replace('row_rendered', 'list_rendered'), 1),
            original.replace(target_hook, target_hook.replace('11715c', '117160'), 1),
            original.removeprefix('#include "at1_system_menu.hpp"\n'))):
        unit.write_text(bad)
        try:
            with pytest.raises(ValueError, match='unreviewed complete name consumer unit'):
                names.snapshot(source, elf)
            # Even a freshly forged inventory cannot bless a foreign UI body.
            fresh = {**binding, 'files': names.inventory(source)}
            refused = tmp_path/f'refused-name-{index}'
            with pytest.raises(ValueError, match='unreviewed complete name consumer unit'):
                names.instrument(source, refused, elf, fresh)
            assert not refused.exists()
        finally:
            unit.write_text(original)
    with pytest.raises(ValueError, match='name input already instrumented'):
        names.snapshot(destination, elf)
    assert names.snapshot(source, elf) == binding
    report['name_ui_list_predecessor_and_tamper_refusals'] = 'PASS'
