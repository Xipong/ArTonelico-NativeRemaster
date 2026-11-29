"""Fresh exact-retail composition and a bounded CPU event-readiness witness."""
from __future__ import annotations
import hashlib
import importlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile

import pytest

ROOT = Path(__file__).resolve().parents[1]
PRIVATE = Path(os.environ.get('AT1_PRIVATE_ROOT', '/home/xipong/agent-work-main/builds/ArTonelicoNative/private'))


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def copy_verified_raw(aot, root, destination, command):
    """Consume the exact authenticated raw translation, not an existing cache."""
    old_command = aot['commands'][1]
    seed_name = 'bootstrap-entries.txt'
    expected_command = [*command[:-1], str(root)]
    expected_command[expected_command.index('--entries')+1] = str(root / seed_name)
    assert old_command == expected_command, 'raw AOT command drift'
    expected = aot['generated_sha256']
    assert sha(destination / seed_name) == expected[seed_name], 'raw AOT seed drift'
    actual = {p.name for p in root.iterdir() if p.is_file()}
    assert actual == expected.keys(), 'raw AOT inventory drift'
    for name, pinned in expected.items():
        source = root / name
        target = destination / name
        shutil.copy2(source, target)
        assert sha(target) == pinned, 'raw AOT content drift: ' + name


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
        frozen = Path(os.environ.get('AT1_COMPOSITION_BUILD_RECEIPT',
                                    PRIVATE/'native-windows/native-first-base-0f24fe2/build-receipt.json'))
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
    modules = {mode: importlib.import_module(build.hook_script(mode).stem)
               for mode, _ in build.NATIVE_TRANSFORMS}
    stems = ('at1_text', 'at1_ui_text', 'at1_system_menu', 'at1_name_text', 'at1_input_prompts', 'at1_story_controls',
             'at1_texture_labels', 'at1_font', 'at1_fastboot', 'at1_widescreen', 'at1_pointer', 'at1_crafting_pointer',
             'at1_dialogue_pointer', 'at1_deferred_enter', 'at1_desktop_pointer', 'at1_recipe_pointer', 'at1_battle_pointer', 'at1_native_')
    bound = [Path(module.__file__) for module in modules.values()] + [
        p for p in (ROOT/'native').glob('*') if p.name.startswith(stems)]
    before = {str(p.relative_to(ROOT)): sha(p) for p in bound if p.is_file()}
    obj = Path(tempfile.mkdtemp(prefix='composition-',dir=os.environ['AGENT_OBJ_DIR']))
    out = Path(os.environ['AGENT_OUT_DIR'])
    report = {'scope': 'fresh raw translation + complete production source transforms; no game/GPU',
              'translator': prior['translator'], 'elf': str(elf), 'elf_sha256': sha(elf), 'stages': [],
              'bootstrap_entries': {name: hex(value) for name, value in seeds.items()},
              'source_before': before}
    stage = obj/'composition-raw'
    stage.mkdir()
    entries = stage/'bootstrap-entries.txt'
    entries.write_text(''.join(f'{value:x}\n' for value in seeds.values()))
    # Frozen historical translators predate the option; a source-bound fresh
    # portable translator must exercise the current production profile.
    aot_args = build.retail_aot_args(report['elf_sha256']) if portable else ()
    command = [str(translator), str(elf), '--entries', str(entries), *aot_args, '--out', str(stage)]
    if portable:
        raw = receipt_path.parent / 'generated-raw'
        copy_verified_raw(aot, raw, stage, command)
        report['translation'] = {'status': 'PASS', 'command': aot['commands'][1],
                                 'source': 'verified portable AOT'}
    else:
        p = subprocess.run(command, capture_output=True, text=True, timeout=120)
        assert p.returncode == 0, p.stdout+p.stderr
        report['translation'] = {'status': 'PASS', 'command': command,
                                 'stdout': p.stdout, 'stderr': p.stderr}
    receipts, stages = {}, {'raw': stage}
    try:
        for mode, module in modules.items():
            destination = obj/('composition-'+mode)
            if mode in ('fmv', 'authored_effect'):
                # Exercise the real snapshot/apply entrypoint shared by Windows
                # build and CI; retain the receipt as the successor will see it.
                binding_path = obj/(mode+'-hooks-binding.json')
                cli = [sys.executable, str(build.hook_script(mode))]
                args = ['--input', str(stage), '--elf', str(elf), '--binding', str(binding_path)]
                for verb, extra in (('snapshot', []), ('apply', ['--output', str(destination)])):
                    invoked = subprocess.run([*cli, verb, *args, *extra], capture_output=True, text=True, timeout=60)
                    assert invoked.returncode == 0, invoked.stdout + invoked.stderr
                receipt = json.loads((destination/dict(build.NATIVE_TRANSFORMS)[mode]).read_text())
                assert (receipt['input'] if mode == 'fmv' else receipt) == json.loads(binding_path.read_text())
            elif mode in ('text', 'widescreen', 'ui_text', 'name_text', 'audio', 'texture_label'):
                receipt = module.instrument(stage, destination, elf, module.snapshot(stage, elf))
            else:
                options = {'desktop_modal': True} if mode in ('pointer', 'recipe_pointer') else {}
                receipt = module.instrument(stage, destination, elf, **options)
            # Mirror the production driver: API helpers may also write their
            # own receipt name, while the build owns one stable artifact name.
            receipt_path = destination / dict(build.NATIVE_TRANSFORMS)[mode]
            if receipt_path.exists():
                assert json.loads(receipt_path.read_text()) == receipt
            else:
                receipt_path.write_text(json.dumps(receipt, indent=2) + '\n')
            # Every stage is an authenticated fresh copy; the next stage may not
            # hide a lost callback behind a stale sidecar.
            receipts[mode] = receipt
            stages[mode] = destination
            report['stages'].append({'stage': mode, 'status': 'PASS',
                                     'receipt_sha256': hashlib.sha256(json.dumps(receipt, sort_keys=True).encode()).hexdigest()})
            print(mode+' PASS', flush=True)
            stage = destination
        after = {name: sha(ROOT/name) for name in before}
        authored_binding = 'authored_effect-hooks-binding.json'
        shutil.copy2(obj/authored_binding, stage/authored_binding)
        report['source_unchanged'] = before == after
        assert before == after, 'canonical source changed during composition; source-only snapshot must be rerun'
        yield modules, receipts, stages, report
    finally:
        (out/'instrumentation-composition.json').write_text(json.dumps(report, indent=2)+'\n')


def test_retail_battle_switch_survives_production_composition(composed):
    _, _, stages, report = composed
    if '--indexed-jump-table' not in report['translation']['command']:
        pytest.skip('fresh retail translator required (tests/run_portable.py --aot)')
    elf = Path(report['elf']).read_bytes()
    # Exact pinned ELF: PT_LOAD maps file 0x1000 to guest 0x100000.
    start = 0xA27A1C - 0x100000 + 0x1000
    slots = struct.unpack_from('<51I', elf, start)
    assert slots[0] == 0x26C3D0 and len(set(slots)) == 47
    for stage in ('raw', 'texture_label'):
        root = stages[stage]
        registry = re.findall(r'\{(0x[0-9A-F]+)u, (\d+)u, &(unit_[0-9A-F]+), entries_[0-9A-F]+\}',
                              (root/'table.cpp').read_text())
        missing = set(slots)
        for base_hex, size, unit in registry:
            base = int(base_hex, 16)
            covered = {pc for pc in missing if base <= pc < base + int(size)}
            if not covered:
                continue
            source = (root/(unit+'.cpp')).read_text()
            dense = re.search(r'entries_[0-9A-F]+\[\d+\] = \{(.*?)\};', source, re.S)
            assert dense, unit
            entries = list(map(int, re.findall(r'\d+', dense[1])))
            for pc in covered:
                entry = entries[(pc-base)//4]
                assert entry and f'case {entry}u: goto L_{pc:08X};' in source
                assert f'\nL_{pc:08X}:\n' in source
            missing -= covered
        assert not missing, (stage, missing)
    report['retail_battle_switch'] = {'slots': len(slots), 'registered_targets': len(set(slots))}


def event_readiness_slice(final, output):
    source = (final/'unit_0025.cpp').read_text()
    # Keep the real dispatch table/cases and contiguous generated bodies. Every
    # omitted fallthrough traps in place; only the original caller's successful
    # continuation at 196104 is a deliberately observed stopping point.
    spans = ((0x194FD0, 0x195104), (0x195D28, 0x196030), (0x1960F8, 0x196104))
    pieces = []
    for lo, hi in spans:
        body = source[source.index(f'\nL_{lo:08X}:\n'):source.index(f'\nL_{hi:08X}:\n')]
        pieces.extend((body, f'\nL_{hi:08X}:\n',
                       '    c.pc = 0x196104; return;\n' if hi == 0x196104 else
                       f'    throw std::runtime_error("omitted fallthrough {hi:08X}");\n'))
    body = ''.join(pieces)
    desktop = ('ps2::at1_desktop_pointer::session().before_instruction(c, 0x00195D74u, '
               'std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));')
    assert body.count(desktop) == 1
    body = body.replace(desktop, '++desktop_boundaries;')  # No input/presentation state in this fixture.
    # Observe entry into the retained original bodies without proxying the hooks.
    for name, entry in (('substitute_variables', 0x194FD0), ('link_labels', 0x195040)):
        branch = f'L_{entry:08X}:\n    if (ps2::at1_event_vm::{name}(c)) return;\n'
        assert body.count(branch) == 1
        body = body.replace(branch, branch + '    ++guest_vm_paths;\n')
    labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
    for label in sorted(set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels):
        body += f'\n{label}: throw std::runtime_error("omitted branch {label}");\n'
    entries = re.search(r'const std::uint16_t entries_0025\[4096\] = \{.*?\n\};', source, re.S)
    cases = [match[0] for match in re.finditer(r'case \d+u: goto (L_[0-9A-F]+);', source)
             if match[1] in labels]
    registry = re.search(r'^\s*\{0x[0-9A-F]+u, \d+u, &unit_0025, entries_0025\},$',
                         (final/'table.cpp').read_text(), re.M)
    assert entries and registry, 'generated event dispatch table or registry row missing'
    output.write_text('\n'.join((entries[0],
        'void unit_0025(Cpu &c, std::uint32_t entry, std::uint32_t depth) {',
        'dispatch_entry: switch (entry) {', *cases, 'default: throw std::runtime_error("omitted event entry");',
        '}', body, '}', f'const ps2::UnitInfo event_unit[] = {{ {registry[0]} }};')))


def test_composed_event_readiness_reaches_guest_continuations(composed, tmp_path):
    _, _, stages, report = composed
    final = stages['texture_label']
    include = tmp_path/'at1_event_readiness.inc'
    event_readiness_slice(final, include)
    upstream = ROOT/'upstream/runtime'
    runtime = upstream/'runtime'
    binary = tmp_path/'event-readiness'
    sources = [ROOT/'tests/composed_event_readiness.cpp', runtime/'src/dispatch.cpp',
               ROOT/'native/at1_event_script.cpp', upstream/'engine/event.cpp']
    sanitize = ('-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie') \
        if os.environ.get('AT1_EVENT_SANITIZE') == '1' else ()
    subprocess.run([*shlex.split(os.environ.get('CXX', 'clang++')), '-mavx2', '-std=c++20', '-O1',
                    *sanitize,
                    *('-I'+str(path) for path in (tmp_path, runtime/'include', ROOT/'native', upstream/'engine/include')),
                    *map(str, sources), '-o', str(binary)], check=True, timeout=120)
    result = subprocess.run([str(binary), report['elf']], capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
    report['event_readiness'] = {'scope': ('generated slices and real dispatch; synthetic named media/formatter; '
                                          'text and desktop boundary witnesses only'),
                                 'result': result.stdout.strip()}
    print(result.stdout, end='')


def test_current_pipeline_preserves_real_callbacks(composed):
    modules, receipts, stages, report = composed
    final = {p.name: p.read_text() for p in stages['texture_label'].glob('unit_*.cpp')}
    text = modules['text']
    assert len(receipts['text']['hooks']) == 9
    assert len(set(receipts['text']['hooks'].values())) == 5
    assert receipts['text']['hooks']['001401E0'] == 'unit_0010.cpp'
    expected = ('L_001401E0:\n'
                '    if (ps2::at1_text::observe(c, 0x001401E0u)) return;\n'
                '    if (ps2::at1_text::take_dialogue_prefix(c)) {\n'
                '        c.r[4].d[0] = c.r[22].d[0];\n'
                '        c.r[31].d[0] = 0x001401E0u;\n'
                '        if (depth < kMaxDepth) unit_0001(c, 259u, depth + 1u);\n'
                '        else { c.pc = 0x0010694Cu; return; }\n'
                '        if (c.pc != 0x001401E0u) [[unlikely]] return;\n'
                '        goto L_001401E0;\n'
                '    }\n'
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
            # An admitted native menu label owns the draw and bypasses both
            # guest hooks. Unclaimed labels keep the original UI/prompt order.
            native_menu = ui.MENU_DRAW if int(pc,16)==0x13233c else ''
            assert tail.startswith(native_menu+ui_call+prompt_call)
        elif int(pc, 16) in (0x1324fc, 0x132e34):
            assert tail.startswith(prompt_call+ui_call)
        else:
            assert tail.startswith(ui_call)
    for pc, owner in receipts['ui_text']['prompt_hooks'].items():
        assert final[owner].count(f'L_{pc}:\n    if (ps2::at1_input_prompts::observe(c, 0x{pc}u)) return;\n') == 1
    assert set(receipts['ui_text']['module_sources']) == {
        'native/at1_ui_text.cpp', 'native/at1_ui_text.hpp',
        'native/at1_input_prompts.cpp', 'native/at1_input_prompts.hpp', 'native/at1_deferred_enter.hpp',
        'native/at1_system_menu.cpp', 'native/at1_system_menu.hpp', 'native/at1_native_ui.hpp',
        'native/at1_text_renderer.hpp',
        'native/at1_text_layout.hpp', 'native/at1_pc_settings_model.hpp',
        'native/at1_window_ui.hpp', 'native/at1_ui_coordinates.hpp', 'native/at1_help_layout.hpp',
        'native/at1_battle_numbers_source.hpp', 'native/at1_encounter_hud_carry.hpp',
        'native/at1_dialogue_scene.hpp', 'native/at1_dialogue_anchor_intent.hpp'}
    assert final['unit_0005.cpp'].count('L_001163E4:\n' + ui.native_list_insertion()) == 1
    assert final['unit_0005.cpp'].count(ui.HELP_LABEL + ui.HELP_MEASURE) == 1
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
            prefix = f'L_{pc:08X}:\n'
            if (name, pc) == ('unit_000A.cpp', 0x128728):
                prefix += '    ps2::at1_scene_capture::sprite_end(c);\n'
            assert final[name].count(prefix+call) == 1
            assert final[name].count(call) == 1
    assert final['unit_0007.cpp'].count('ps2::at1_battle_pointer::scoped_read(c, ps2::at1_desktop_pointer::session().selector_pressed(') == 1
    names = modules['name_text']
    for pc, owner in receipts['name_text']['hooks'].items():
        hook = {'00116588': names.ENTRY, '00117640': names.FINISH}[pc]
        assert final[owner].count(f'L_{pc}:\n' + hook) == 1
    report['actual_text_ui_prompt_battle_name_callbacks'] = 'PASS'
    assert final['unit_0000.cpp'].count('session().prepare(c)') == 1
    assert final['unit_0000.cpp'].count('session().finish(c)') == 1
    for pc, continuation in modules['resource'].LZR_CONTINUATIONS.items():
        assert final['unit_0000.cpp'].count(f'L_{pc:08X}:\n') == 1
        assert final['unit_0000.cpp'].count(
            f'ps2::at1_native_lzr::decode(c, ps2::at1_native_lzr::Continuation::{continuation})') == 1
    assert 'L_0010397C:\n' not in final['unit_0000.cpp']
    expected_resource_hooks = {
        '001003C0', '00102298', '0010243C', '001037F0', '0010694C',
        '00125C00', '00126790', '00127F08', '00128728', '0014EFE4',
        '0014F0D4', '0014F4A0', '0014FDA8', '001AF104', '001AF14C',
        '001B248C', '001B24B0', '001DB6E8', '002DBAF0', '002DBB60',
        '002DBB7C', '002DD488', '002DD6C0', '003D5B7C', '003D5BB8',
        '003D5BDC', '003D5C18', '003D7064', '003D70DC', '003D7158', '003D7178'}
    expected_resource_hooks.update(f'{pc:08X}' for pc, _, _ in modules['resource'].ITEM_EFFECT_HOOKS.values())
    expected_resource_hooks.update(('0015C000', '0015C33C', '0015CAD0', '0015D184', '0015D848',
                                    '0015F730', '003DBF5C', '00342308',
                                    '00127ABC', '00127CA4', '00127EE0', '00127EFC',
                                    '00195D4C', '00195DA0', '00194FD0', '00195040'))
    expected_resource_hooks.update(('001A1FA8', '001A271C', '001A2964', '001A2C98',
                                    '001A3024', '001A3134', '001A350C'))
    assert set(receipts['resource']['hooks']) == expected_resource_hooks
    # The final production graph retains saved entry identities, but never
    # reintroduces either replaced instruction body after later transforms.
    for begin, end, owner, continuations in (
        (0x3d5b7c, 0x3d5c40, 'at1_native_memory::fill', modules['resource'].MEMSET_CONTINUATIONS),
        (0x3d7064, 0x3d71a0, 'at1_native_strings::length', modules['resource'].STRLEN_CONTINUATIONS),
    ):
        body = modules['resource'].block(final['unit_00B5.cpp'], begin, end)
        assert body.count(f'ps2::{owner}(c,') == len(continuations)
        assert all(token not in body for token in ('ld8(', 'ld64(', 'ld128(', 'st8(', 'st64(', 'st128('))
    # All five Qmap families enter the retained world owner. Their old CPU
    # projection and PACKED writer cannot reappear in a later transform.
    for kind, pc in enumerate((0x15C000, 0x15C33C, 0x15CAD0, 0x15D848, 0x15D184)):
        assert final['unit_0017.cpp'].count(
            f'L_{pc:08X}:\n    ps2::at1_qmap_atlas::render_world<{kind}>(c, 0x{pc:08X}u, depth);\n') == 1
    for retired in ('::emit_quad_packet(', '::project_corners<', 'at1_qmap_motion'):
        assert retired not in final['unit_0017.cpp']
    audio_hooks = receipts['audio']['hooks']
    assert len(audio_hooks) == 37
    for pc in modules['audio'].HOOKS:
        hook = audio_hooks[f'{pc:08X}']
        assert final[hook['file']].count(f'    ps2::at1_native_music::observe(c, 0x{pc:08X}u);\n') == 1
    # Replacement, loop witnesses and ADX fast paths have distinct callbacks.
    # Labels do not own these units: retain all producer bytes and call order.
    for name in {hook['file'] for hook in audio_hooks.values()}:
        assert final[name] == (stages['audio']/name).read_text()
    labels = modules['texture_label']
    # The live producer must bind the same canonical modules as build
    # admission, including generated typography/layout dependencies.
    label_sources = importlib.import_module('build_windows').TEXTURE_LABEL_NATIVE_SOURCES
    assert receipts['texture_label']['module_sources'] == {
        name: sha(ROOT/name) for name in (*label_sources, 'native/at1_native_ui.hpp')}
    assert receipts['texture_label']['input']['files'] == {
        p.name: sha(p) for p in stages['authored_effect'].iterdir()}
    # The default build includes both bounded wave owners; authenticated
    # code generation and late texture-label instrumentation must not drop one.
    for stage in (stages['authored_effect'], stages['texture_label']):
        dispatch = (stage/'unit_001F.cpp').read_text()
        assert dispatch.count('::stage_mode5(c)') == 1
        assert dispatch.count('::stage_wave(c)') == 1
        assert dispatch.count('L_0017F1A8:\n    ps2::at1_effect_graph_cut::finish(c, ps2::at1_effect_graph_cut::Author::mode5);\n') == 1
        assert dispatch.count('L_0017F24C:\n    ps2::at1_effect_graph_cut::finish(c);\n') == 1
        assert '::at1_hse_pose_cut::' not in (stage/'unit_0009.cpp').read_text()

    assert final['unit_0005.cpp'].count('L_00116690:\n' + labels.CENTER_INSERTION) == 1
    assert final['unit_0006.cpp'].count(labels.ENTRY + labels.INSERTION) == 1
    text = modules['text']
    assert final['unit_0006.cpp'].count(text.HYMMNOS_BATCH + text.HYMMNOS_SPLIT) == 1
    report['status'] = 'PASS'


def test_fmv_stage_authenticates_and_preserves_the_complete_production_unit(composed):
    modules, receipts, stages, report = composed
    fmv, wide, model = (modules['fmv'], modules['widescreen'], modules['resource'].model_resource)
    unit = 'unit_0013.cpp'
    prior = (stages['widescreen']/unit).read_text()
    fmv_source = (stages['fmv']/unit).read_text()
    final = (stages['texture_label']/unit).read_text()
    assert receipts['fmv']['input']['files'] == {p.name: sha(p) for p in stages['widescreen'].iterdir()}
    assert {name for name, value in receipts['fmv']['files'].items()
            if value != receipts['fmv']['input']['files'][name]} == {unit}
    assert receipts['fmv']['files'][unit] == sha(stages['fmv']/unit)
    assert receipts['fmv']['input']['elf']['sha256'] == report['elf_sha256']
    assert (stages['texture_label']/fmv.RECEIPT_NAME).read_bytes() == (stages['fmv']/fmv.RECEIPT_NAME).read_bytes()

    # Undo only the three authenticated labels and the bounded DMA call scope. The
    # complete predecessor (including fastboot, model visibility and the legacy
    # movie_packet observer at the original GIF submission) must be unchanged.
    stripped = fmv_source.removeprefix('#include "at1_fmv_hooks.hpp"\n')
    for pc, hook, word in (('0014D514', 'arm', '0C04D46B'), ('0014D554', 'ready', '0C041A53'),
                           ('0014D598', 'finish', '0C060B84')):
        assert receipts['fmv']['input']['elf']['words'][pc] == word
        label = f'L_{pc}:\n'
        call = f'    ps2::gs::at1_fmv::{hook}(c);\n'
        assert stripped.count(label + call) == final.count(label + call) == final.count(call) == 1
        stripped = stripped.replace(label + call, label, 1)
    leaf = 'unit_000D(c, 131u, depth + 1u);'
    scoped = '{ ps2::gs::at1_fmv::RollDmaScope source(c); ' + leaf + ' }'
    assert stripped.count(scoped) == final.count(scoped) == 1
    start = stripped.index('L_0014D514:\n')
    end = stripped.index('L_0014D51C:\n', start)
    assert stripped[start:end].count('if (depth < kMaxDepth) ' + scoped) == 1
    assert stripped.replace(scoped, leaf, 1) == prior
    assert final.count('L_0014D554:\n    ps2::gs::at1_fmv::ready(c);\n' + wide.MOVIE_CALL) == 1
    assert model.inverse(final, unit) == fmv_source
    for pc, hook in model.SITES[unit].items():
        assert final.count(f'L_{pc:08X}:\n    ps2::at1_model_resource_hooks::{hook}(c);\n') == 1
    runtime = ROOT/'upstream/runtime'
    headers = importlib.import_module('build_windows').game_inputs(stages['texture_label'], runtime)['runtime_headers']
    for name in ('runtime/include/at1_fmv_hooks.hpp', 'runtime/include/at1_fmv_frame.hpp'):
        assert headers[name]['sha256'] == sha(runtime/name)
    assert headers['native/at1_fmv_subtitles.hpp']['sha256'] == sha(ROOT/'native/at1_fmv_subtitles.hpp')
    report['fmv_exact_composition'] = 'PASS'


def test_scene_list_boundary_preserves_pinned_model_lifecycle(composed):
    modules, _, stages, _ = composed
    wide, model = modules['widescreen'], modules['resource'].model_resource
    name = 'unit_0013.cpp'
    transformed = (stages['widescreen']/name).read_text()
    fastboot = (stages['fastboot']/name).read_text()
    predecessor = transformed.removeprefix(wide.INCLUDE)
    movie = 'L_0014D554:\n'
    assert wide.model_visibility_stage(predecessor, inverse=True) == fastboot.replace(
        movie, movie+wide.MOVIE_CALL, 1)
    # Two original lifecycle blocks end at the new native entries. A marker
    # before either label would change a downstream hash on untouched code.
    for lo, hi, _, _ in model.SPANS[name]:
        assert model.block(transformed, lo, hi) == model.block(fastboot, lo, hi)
    model.validate((stages['fmv']/name).read_text(), name)
    with pytest.raises(ValueError, match='native scene owner inverse body drift'):
        wide.model_visibility_stage(predecessor.replace('::project_model(c,', '::foreign(c,', 1), inverse=True)


def test_fmv_stage_refuses_foreign_elf_unit_and_stage_order(composed, tmp_path):
    modules, _, stages, report = composed
    fmv = modules['fmv']
    elf = Path(report['elf'])
    source = tmp_path/'fmv-input'
    source.mkdir()
    (source/'units.hpp').write_bytes((stages['widescreen']/'units.hpp').read_bytes())
    unit = source/'unit_0013.cpp'
    prior = (stages['widescreen']/unit.name).read_bytes()
    unit.write_bytes(prior)
    binding = fmv.snapshot(source, elf)
    destination = tmp_path/'not-created'
    for bad in ((stages['raw']/unit.name).read_bytes(), (stages['fastboot']/unit.name).read_bytes(),
                (stages['fmv']/unit.name).read_bytes(), (stages['resource']/unit.name).read_bytes(),
                prior + b'// foreign edit outside hooks\n', prior.replace(b'.movie_packet()', b'.foreign()', 1)):
        unit.write_bytes(bad)
        forged = {**binding, 'files': {**binding['files'], unit.name: sha(unit)}}
        with pytest.raises(ValueError, match='FMV .*composition'):
            fmv.instrument(source, destination, elf, forged)
        assert not destination.exists()
    unit.write_bytes(prior)
    foreign = tmp_path/'foreign.elf'
    data = elf.read_bytes()
    foreign.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
    with pytest.raises(ValueError, match='retail FMV ELF'):
        fmv.instrument(source, destination, foreign, binding)
    assert not destination.exists()
    assert fmv.snapshot(source, elf) == binding
    foreign_unit = source/'unit_0014.cpp'
    foreign_unit.write_bytes(b'#include "at1_fmv_hooks.hpp"\n')
    with pytest.raises(ValueError, match='already contains producer hooks'):
        fmv.snapshot(source, elf)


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
    name = 'unit_0007.cpp'
    raw = (stages['raw']/name).read_text()
    # Both optional paths are production inputs: text/UI alone, desktop before
    # battle, and desktop+battle. The raw+battle path uses the same exact owner.
    variants = {stage: (stages[stage]/name).read_text()
                for stage in ('raw', 'text', 'pointer', 'recipe_pointer', 'battle_pointer')}
    variants['raw_battle'] = battle.transform_unit(name, raw)
    sources = {path.name: path.read_text() for path in stages['raw'].glob('unit_*.cpp')}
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
    # UI changes its draw/layout owners, including the dialogue prefix,
    # battle caption width and rank-up text. Validation preserves the selector.
    before, after = receipts['ui_text']['input']['files'], receipts['ui_text']['files']
    assert {owner for owner in before if before[owner] != after[owner]} == {
        'unit_0005.cpp', 'unit_000C.cpp', 'unit_000F.cpp', 'unit_0010.cpp',
        'unit_0026.cpp', 'unit_0027.cpp', 'unit_006E.cpp', 'unit_0073.cpp',
        'unit_0076.cpp', 'unit_0085.cpp', 'unit_0087.cpp'}
    assert (stages['ui_text']/ui.ATTACK_CAPTION_UNIT).read_text().count(ui.ATTACK_CAPTION_HOOK) == 1
    for owner, pc in (('0026', '0019BF84'), ('0027', '0019C010'), ('0076', '002D94A8')):
        text = (stages['texture_label']/f'unit_{owner}.cpp').read_text()
        assert text.count(f'ps2::at1_ui_text::observe(c, 0x{pc}u);') == 1
    assert (stages['ui_text']/name).read_text() == variants['battle_pointer']
    report['page_full_pin_composition_and_foreign_edit_refusals'] = 'PASS'


def test_recipe_pins_preserve_exact_menu_keyboard_overlap(composed):
    modules, _, stages, report = composed
    ui = modules['ui_text']
    recipe, modal = 'unit_0085.cpp', 'unit_000F.cpp'
    predecessor = {name: (stages['battle_pointer']/name).read_text() for name in (recipe, modal, 'unit_0005.cpp')}
    # The two dialogue-anchor observers share this unit. Removing exactly their
    # authenticated insertions must recover the complete earlier modal owner.
    modal_after = (stages['ui_text']/modal).read_text()
    for pc in ('0013F9E4', '0013FCC0'):
        label = f'L_{pc}:\n'
        hook = f'    ps2::at1_text::observe(c, 0x{pc}u);\n'
        assert modal_after.count(label + hook) == modal_after.count(hook) == 1
        modal_after = modal_after.replace(label + hook, label, 1)
    assert modal_after == predecessor[modal]
    assert 'menu_keyboard_observe(c, 0x0013CC38u,' in predecessor[modal]
    image = ui.PROFILE.validate(Path(report['elf']).read_bytes())
    assert (stages['ui_text']/recipe).read_text() == ui.instrument_recipe_message(predecessor[recipe], image)
    for bad in (predecessor[modal].replace('menu_keyboard_observe(c, 0x0013CC38u,',
                                          'menu_keyboard_observe(c, 0x0013CC3Cu,', 1),
                predecessor[modal].replace('L_0013CCA4:\n', 'L_0013CCA4:\n    foreign(c);\n', 1)):
        assert bad != predecessor[modal]
        with pytest.raises(ValueError, match='Recipe complete AOT body drift 0013CC18'):
            ui.validate_recipe_consumers({**predecessor, modal: bad})
    report['recipe_modal_predecessor_and_foreign_edit_refusals'] = 'PASS'


def test_selector_inverse_requires_complete_recipe_and_battle_replay(composed):
    modules, _, stages, report = composed
    recipe, battle, ui = (modules[mode] for mode in ('recipe_pointer', 'battle_pointer', 'ui_text'))
    name = 'unit_0007.cpp'
    raw = (stages['raw']/name).read_text()
    upstream = (stages['pointer']/name).read_text()
    current = (stages['recipe_pointer']/name).read_text()
    battled = (stages['battle_pointer']/name).read_text()
    assert recipe.desktop_selector_original(upstream) == raw
    assert recipe.desktop_selector_original(current) == raw
    assert battle.transform_unit(name, current) == battled
    assert ui.page_selector_original(current) == raw
    assert ui.page_selector_original(battled) == raw
    # Downstream recovery must not make the recipe producer accept itself.
    with pytest.raises(ValueError, match='pinned complete desktop AOT unit drift'):
        recipe.transform_unit(name, current, desktop_modal=True)
    observer = next(line+'\n' for line in current.splitlines() if '.shop_quantity_observe(' in line)
    cancelled = next(line+'\n' for line in current.splitlines() if '.selector_cancel_pressed(' in line)
    original_cancel = '    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));\n'
    for bad in (
            current.replace(observer, '', 1),
            current.replace(observer, observer+observer, 1),
            current.replace(cancelled, original_cancel, 1),
            current.replace('.shop_quantity_pressed(c, ', '.shop_quantity_pressed(foreign, ', 1),
            current+'// foreign edit outside recipe seams\n'):
        for recover in (recipe.desktop_selector_original, ui.page_selector_original):
            with pytest.raises(ValueError, match='drift'):
                recover(bad)
        with pytest.raises(ValueError, match='pinned complete AOT unit drift'):
            battle.transform_unit(name, bad)
    operand = 'ld32((c.r[15].w[0] - 5584u))'
    ring = f'ps2::at1_battle_pointer::scoped_ring_read(c, {operand}, 0x11edf4u)'
    assert battled.count(ring) == 1
    for bad in (battled.replace(ring, operand), battled.replace(ring, ring.replace('0x11edf4u', '0x11edf8u')),
                battled.replace('::scoped_ring_read(c,', '::scoped_ring_read(d,', 1),
                battled.replace('.shop_quantity_pressed(c,', '.shop_quantity_pressed(d,', 1),
                battled+'// foreign\n'):
        assert bad != battled
        with pytest.raises(ValueError, match='drift'):
            ui.page_selector_original(bad)
    assert (stages['recipe_pointer']/name).read_text() == current
    assert (stages['battle_pointer']/name).read_text() == battled
    report['selector_complete_recipe_and_battle_replay'] = 'PASS'


def test_scene_sprite_preserves_the_authenticated_battle_observer(composed):
    modules, _, stages, report = composed
    battle, resource = modules['battle_pointer'], modules['resource']
    name = 'unit_000A.cpp'
    raw = (stages['raw']/name).read_text()
    predecessor = (stages['name_text']/name).read_text()
    current = (stages['resource']/name).read_text()
    # The battle inverse preserves the earlier native visibility predicate.
    # Its separate strict inverse must still recover the complete raw unit.
    wide = modules['widescreen']
    native_predecessor = battle.observer_original(name, predecessor)
    assert wide.visibility_original(native_predecessor, name) == raw
    assert native_predecessor == (stages['widescreen']/name).read_text()
    assert resource.instrument_sprite_capture(predecessor, name) == current
    assert resource.inverse_sprite_capture(current) == predecessor
    observer = '    ps2::at1_battle_pointer::notify(c, ps2::at1_battle_pointer::Seam::body_drawn);\n'
    assert current.count(observer) == 1
    assert 'L_00128728:\n    ps2::at1_scene_capture::sprite_end(c);\n'+observer in current
    for bad in (predecessor.replace(observer, '', 1),
                predecessor.replace(observer, observer+observer, 1),
                predecessor.replace(observer, observer.replace('body_drawn', 'primitive_drawn'), 1),
                predecessor+'// foreign battle predecessor edit\n',
                predecessor.replace(battle.INCLUDE, '', 1)):
        assert bad != predecessor
        with pytest.raises(ValueError, match='drift'):
            resource.instrument_sprite_capture(bad, name)
    assert (stages['name_text']/name).read_text() == predecessor
    report['scene_sprite_authenticated_battle_observer'] = 'PASS'


def test_page_glyph_pins_authenticate_wide_predecessor_without_rewriting_output(composed):
    modules, receipts, stages, report = composed
    ui, wide = modules['ui_text'], modules['widescreen']
    profile = ui.load_profile()
    owners = {f"unit_{span['unit']}.cpp" for span in profile.menu_evidence['source_spans']
              if span['name'] in ui.PAGE_BODY_NAMES}
    sources = {path.name: path.read_text() for path in stages['raw'].glob('unit_*.cpp')}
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
    assert wide_source.count(wide.FLOOR_CAMERA_CALL) == 1
    for bad in (
            wide_source.replace(seam, 'text_xyz(c.r[15].d[0])', 1),
            wide_source.replace(observer, observer.replace('observe', 'foreign'), 1),
            wide_source + '// foreign predecessor edit outside glyph body\n',
            wide_source.replace(wide.INCLUDE, '', 1),
            wide_source.replace(wide.FLOOR_CAMERA_CALL, wide.FLOOR_CAMERA_CALL * 2, 1),
            wide_source.replace(wide.FLOOR_CAMERA_INCLUDE, '', 1),
            wide.floor_camera_original(wide_source, name)):
        with pytest.raises(ValueError, match='System glyph'):
            ui.page_glyph_original(bad)
        with pytest.raises(ValueError, match='complete AOT body drift: glyph_packet'):
            ui.validate_page_aot(profile, {**sources, name: bad})
    # Authentication retains both adjacent observers and unchanged source XYZ stores.
    ui_source = (stages['ui_text']/name).read_text()
    assert ui_source.count(seam) == wide_source.count(seam)
    assert ui_source.count(wide.FLOOR_CAMERA_CALL) == 1
    assert (stages['battle_pointer']/name).read_text() == wide_source
    report['page_glyph_wide_predecessor_and_foreign_edit_refusals'] = 'PASS'


def test_name_stage_authenticates_ui_list_and_complete_predecessor(composed, tmp_path):
    modules, receipts, stages, report = composed
    ui, names = modules['ui_text'], modules['name_text']
    recipe_list = (stages['recipe_pointer']/'unit_0005.cpp').read_text()
    assert modules['recipe_pointer'].desktop_row_original(recipe_list) == (stages['raw']/'unit_0005.cpp').read_text()
    elf = Path(os.environ.get('AT1_ELF', ROOT/'game-data/boot.elf'))
    source = tmp_path/'ui-name-input'
    source.mkdir()
    for name in ('units.hpp', 'unit_0005.cpp', 'unit_000C.cpp'):
        (source/name).write_bytes((stages['ui_text']/name).read_bytes())
    unit = source/'unit_0005.cpp'
    original = unit.read_text()
    binding = names.snapshot(source, elf)
    destination = tmp_path/'name-output'
    names.instrument(source, destination, elf, binding)
    assert (destination/unit.name).read_bytes() == (stages['name_text']/unit.name).read_bytes()
    assert unit.read_text() == original
    resume = receipts['ui_text']['system_page']['binding']['native_list_resume']
    field = f'.native_list_resume = {resume}u'
    branch = 'if (native == 2) goto L_00116404;'
    assert original.count(field) == original.count(branch) == 1
    observer = next(line+'\n' for line in original.splitlines() if '.recipe_observe(' in line)
    target = next(line+'\n' for line in original.splitlines() if '.items_target_observe(' in line)
    for index, bad in enumerate((
            original.replace(field, f'.native_list_resume = {resume + 4}u', 1),
            original.replace(branch, 'if (native == 2) goto L_00116408;', 1),
            original.replace(observer, '', 1),
            original.replace(target, '', 1),
            original.replace(target, target+target, 1),
            original + '// foreign complete predecessor edit\n',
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


def test_portrait_hooks_survive_the_pinned_complete_consumer_chain(composed):
    modules, _, stages, _ = composed
    wide, recipe = modules['widescreen'], modules['recipe_pointer']
    name = 'unit_0005.cpp'
    original = (stages['raw']/name).read_text()
    predecessor = (stages['widescreen']/name).read_text()
    assert recipe.desktop_original(name, predecessor) == original
    hooks = tuple(f'    {wide.SESSION}.portrait_packet_store(c, {kind}u);\n' for kind in (0, 3))
    for stage in ('widescreen', 'recipe_pointer', 'ui_text', 'name_text', 'texture_label'):
        text = (stages[stage]/name).read_text()
        assert all(text.count(hook) == 1 for hook in hooks), stage
    for bad in (predecessor.replace(hooks[0], ''),
                predecessor.replace(hooks[1], 2*hooks[1]),
                predecessor.replace(hooks[0], hooks[0].replace('0u','1u')),
                predecessor + '// foreign edit outside both portrait writers\n'):
        with pytest.raises(ValueError, match='drift'):
            recipe.desktop_original(name, bad)


def test_party_sprite_receipts_survive_system_and_caption_consumers(composed):
    modules, _, stages, _ = composed
    wide, ui = modules['widescreen'], modules['ui_text']
    hooks = [wide.BATTLE_SPRITE_STORES[pc] for pc in (0x114a00, 0x114f14)]
    name = 'unit_0005.cpp'
    for stage in ('widescreen', 'ui_text', 'name_text', 'texture_label'):
        text = (stages[stage] / name).read_text()
        assert all(text.count(hook) == 1 for hook in hooks), stage
    predecessor = (stages['widescreen'] / name).read_text()
    for bad in (predecessor.replace(hooks[0], hooks[0] * 2),
                predecessor.replace(hooks[1], hooks[1].replace('true', 'false'))):
        with pytest.raises(ValueError, match='drift'):
            ui.instrument_native_list(bad)
