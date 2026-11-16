#!/usr/bin/env python3
"""Add UI begin/end/threshold guards AFTER the existing text-ascii stage.

The parent must call at1_ui_text::observe first inside at1_text::observe for the
already instrumented shared 1321D4/132CD8 metric labels. Do not double-inject them.
Input is read-only; output must be a fresh, disjoint, owned directory.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
from compile_native_text_overlay import BINDING, load_json, exact_keys
from instrument_text_units import inventory
from game_source_bindings import UI_PROFILE_PATH, inspect_system_menu, load_profile

PROFILE = load_profile()
if PROFILE.elf_sha256 != BINDING['elf_sha256'] or PROFILE.serial != BINDING['serial']:
    raise ValueError('UI profile and text package source disagree')
HOOKS = PROFILE.group('ui')
# Prompt leaf is a real native sprite consumer, not an ordinary glyph hook.
PROMPT_HOOKS = PROFILE.group('prompt')
# Already injected by the text stage, delegated core -> UI BEFORE the native
# pointer store. Do not add a second UI call or another generated-unit change.
DELEGATED_COPIES = PROFILE.group('copy')
DELEGATED_METRICS = PROFILE.group('metric')


def active_profile(profile=None):
    if profile is None:
        profile = load_profile()
        if profile.elf_sha256 != BINDING['elf_sha256'] or profile.serial != BINDING['serial']:
            raise ValueError('UI profile and text package source disagree')
    required = {
        'ui': {'ui.draw.begin', 'ui.draw.end', 'ui.measure.begin',
               'ui.measure.threshold', 'ui.measure.end'},
        'prompt': {'ui.prompt.sprite'}, 'copy': {'ui.text.copy'},
        'metric': {'ui.draw.advance', 'ui.measure.advance'},
    }
    if any({hook.name for hook in profile.hooks if hook.group == group} != names
           for group, names in required.items()):
        raise ValueError('UI profile does not match the native observer contract')
    return profile


def sha(data):
    return hashlib.sha256(data).hexdigest()


def system_widget_binding(profile, image):
    """Recover layout operands from the exact original pure preparation body.

    Indices are instruction positions in the source-bound function, not guest
    addresses or independent layout constants. Its complete hash pins the
    control flow and arithmetic, while form checks make extraction fail closed.
    """
    evidence = profile.menu_evidence
    proof = evidence['system_menu']['native_widget_prepare']
    spans = {s['name']: s for s in evidence['source_spans']}
    span = spans['system_widget_values']
    begin, end = int(span['begin'], 16), int(span['end'], 16)
    raw = image.read(begin, end - begin)
    if sha(raw) != proof['source_sha256'] or len(raw) != 119 * 4:
        raise ValueError('System widget preparation source body drift')
    words = struct.unpack('<119I', raw)

    def immediate(index, opcode, rs, rt, signed=False):
        word = words[index]
        if (word >> 26, word >> 21 & 31, word >> 16 & 31) != (opcode, rs, rt):
            raise ValueError('System widget preparation instruction form drift')
        result = word & 0xffff
        return result - 0x10000 if signed and result & 0x8000 else result

    def address(high, low, target):
        return (immediate(high, 15, 0, 15) << 16) + immediate(low, 9, 15, target, True)

    info = inspect_system_menu(image, evidence)
    if info['rows'] != 6 or info['widget_template']['stride'] != 48:
        raise ValueError('System native preparation requires recovered six-row layout')
    gp = int(proof['global_pointer'], 16)
    selection_table, arrow_table = address(4, 5, 3), address(7, 8, 5)
    selections = list(struct.unpack('<6I', image.read(selection_table, 24)))
    arrows = list(struct.unpack('<6I', image.read(arrow_table, 24)))
    choice_tables = [gp + immediate(i, 9, 28, 14, True) for i in (51, 57, 63)]
    choices = [list(struct.unpack('<2I', image.read(table, 8))) for table in choice_tables]
    draw = spans['system_draw']
    draw_begin, draw_end = int(draw['begin'], 16), int(draw['end'], 16)
    call_sites = [pc for pc in range(draw_begin, draw_end, 4)
                  if image.u32(pc) >> 26 == 3 and
                  ((pc + 4) & 0xf0000000 | (image.u32(pc) & 0x03ffffff) << 2) == begin]
    if len(call_sites) != 1 or image.u32(draw_begin) >> 16 != 0x27bd:
        raise ValueError('System native preparation caller/frame drift')
    stack_word = image.u32(draw_begin) & 0xffff
    if not stack_word & 0x8000:
        raise ValueError('System draw frame is not a stack allocation')
    layout = {
        'selection': selections, 'arrows': arrows,
        'choices': [immediate(i, 43, 11, 15) for i in (54, 60, 66)],
        'meters': [
            [immediate(69, 32, 8, 15), immediate(68, 43, 11, 15), immediate(67, 9, 0, 15),
             immediate(77, 43, 11, 15), immediate(85, 37, 11, 15),
             immediate(88, 41, 11, 15), immediate(90, 43, 11, 15)],
            [immediate(93, 32, 8, 15), immediate(92, 43, 11, 15), immediate(91, 9, 0, 15),
             immediate(100, 43, 11, 15), immediate(108, 37, 11, 15),
             immediate(111, 41, 11, 15), immediate(113, 43, 11, 15)],
        ],
        'modes': [immediate(i, 41, 11, 15) for i in (115, 118)],
        'stride': immediate(6, 9, 0, 9), 'visibility_offset': immediate(20, 41, 15, 0),
        'extent': immediate(70, 9, 0, 12), 'divisor': immediate(72, 9, 0, 13),
        'knob_bias': immediate(87, 9, 15, 15, True),
    }
    # Shared operands are an API contract of the native implementation.
    if (layout['stride'] != immediate(10, 9, 0, 10) or
        layout['divisor'] != 100 or layout['extent'] != 250 or
        layout['knob_bias'] != immediate(110, 9, 15, 15, True) or
        [m[0] for m in layout['meters']] != [4, 3] or
        [immediate(i, 36, 8, 15) for i in (49, 55, 61)] != [0, 1, 2] or
        any(immediate(i, 32, 8, 15) != 5 for i in (114, 116))):
        raise ValueError('System native preparation semantic operands drift')
    widget_bytes = info['widget_template']['records_before_terminator'] * layout['stride']
    writes = [(i * layout['stride'] + layout['visibility_offset'], 2)
              for i in selections + arrows + [i + 1 for i in arrows]]
    writes += [(offset, 4) for offset in layout['choices']]
    writes += [(m[i], 4 if i in (1, 3, 6) else 2) for m in layout['meters'] for i in (1, 3, 4, 5, 6)]
    writes += [(offset, 2) for offset in layout['modes']]
    if any(offset < 0 or offset + size > widget_bytes or offset % size for offset, size in writes):
        raise ValueError('System native preparation field exceeds original widget storage')
    return {
        'entry': begin, 'continuation': call_sites[0] + 8, 'global_pointer': gp,
        'owner_bytes': info['owner_stack_bytes'], 'caller_stack_bytes': 0x10000 - stack_word,
        'selected_offset': immediate(13, 33, 4, 15),
        'widgets': int(info['widget_template']['address'], 16), 'widget_bytes': widget_bytes,
        'settings': address(1, 2, 8), 'selection_table': selection_table,
        'arrow_table': arrow_table, 'instruction_budget': proof['instruction_budget'],
        'choice_tables': choice_tables, 'choice_sources': choices, 'layout': layout,
    }


def system_widget_prefix(binding):
    def number(value):
        return f'{value}u' if value >= 0 else str(value)

    def array(values):
        return '{{' + ', '.join(array(v) if isinstance(v, list) else number(v) for v in values) + '}}'

    lines = ['#include "at1_system_menu.hpp"', 'namespace {',
             'constexpr ps2::at1_system_menu::Binding at1_system_menu_binding{']
    for name, value in binding.items():
        if name == 'layout':
            lines.append('    .layout = {')
            for field, item in value.items():
                if field == 'meters':
                    rendered = '{{' + ', '.join('{' + ', '.join(map(number, row)) + '}' for row in item) + '}}'
                else:
                    rendered = array(item) if isinstance(item, list) else number(item)
                lines.append(f'        .{field} = {rendered},')
            lines.append('    },')
        else:
            lines.append(f'    .{name} = {array(value) if isinstance(value, list) else number(value)},')
    return '\n'.join(lines + ['};', '}', ''])


def snapshot(folder, elf, *, profile=None):
    profile = active_profile(profile)
    data = Path(elf).read_bytes()
    image = profile.validate(data)
    system_widget_binding(profile, image)
    return {'format': 'at1-ui-unit-input-v2', 'elf_sha256': sha(data),
            'profile_id': profile.name, 'profile_sha256': profile.profile_sha256,
            'files': inventory(folder)}


def instrument(folder, output, elf, binding, *, profile=None):
    check_profile_file = profile is None
    profile = active_profile(profile)
    hooks, prompt_hooks = profile.group('ui'), profile.group('prompt')
    copies, metrics = profile.group('copy'), profile.group('metric')
    folder, output = Path(folder), Path(output)
    if output.exists() or output.is_symlink():
        raise ValueError('refusing existing UI output')
    if output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('UI input/output overlap')
    exact_keys(binding, ('format', 'elf_sha256', 'profile_id', 'profile_sha256', 'files'),
               'UI generated input binding (regenerate pre-profile snapshots)')
    if binding != snapshot(folder, elf, profile=profile):
        raise ValueError('UI generated source binding drift')
    files = {name: (folder/name).read_bytes() for name in binding['files']}
    if {n: sha(b) for n, b in files.items()} != binding['files']:
        raise ValueError('UI input changed during copy')
    sources = {n: b.decode('utf-8') for n, b in files.items() if n.endswith('.cpp')}
    if any('at1_ui_text::observe' in text or 'at1_ui_text.hpp' in text for text in sources.values()):
        raise ValueError('UI input already instrumented')
    # Pinned existing metric instructions route through the parent adapter. Its
    # source integration must delegate to UI first; no global dispatch hook.
    for pc in metrics:
        marker = f'if (ps2::at1_text::observe(c, 0x{pc:08X}u)) return;'
        if sum(t.count(marker) for t in sources.values()) != 1:
            raise ValueError('UI stage requires existing text-ascii metric hooks')
    for pc, (first, _) in (copies | metrics).items():
        marker = f'    if (ps2::at1_text::observe(c, 0x{pc:08X}u)) return;\n'
        label = f'L_{pc:08X}:\n'
        owners = [text for text in sources.values() if label in text]
        if len(owners) != 1 or owners[0].count(label) != 1 or sum(t.count(marker) for t in sources.values()) != 1:
            raise ValueError('missing/duplicate UI delegated source-copy/metric observer/label')
        after = owners[0].split(label, 1)[1]
        if not after.startswith(marker):
            raise ValueError('UI stage requires existing source-copy/metric observer before original instruction')
        after = after[len(marker):]
        after = re.sub(r'^    probe\(c, 0x'+f'{pc:08X}'+r'u\);\n', '', after, count=1)
        if not after.startswith('    '+first+'\n'):
            raise ValueError('UI delegated copy/metric instruction/form drift')
    targets = {}
    for pc, (first, _) in (hooks | prompt_hooks).items():
        label = f'L_{pc:08X}:\n'
        hits = [name for name, text in sources.items() if re.search('^'+re.escape(label), text, re.M)]
        if len(hits) != 1 or sources[hits[0]].count(label) != 1:
            raise ValueError(f'missing/duplicate UI hook label {pc:08X}')
        name = hits[0]
        if not re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', name):
            raise ValueError('unknown UI hook owner')
        after = sources[name].split(label, 1)[1]
        after = re.sub(r'^    probe\(c, 0x'+f'{pc:08X}'+r'u\);\n', '', after, count=1)
        if not after.startswith('    '+first+'\n'):
            raise ValueError(f'unknown UI hook instruction/form {pc:08X}')
        targets[pc] = name
    transformed = dict(files)
    for pc, name in targets.items():
        text = transformed[name].decode('utf-8')
        label = f'L_{pc:08X}:\n'
        ui_call = f'    if (ps2::at1_ui_text::observe(c, 0x{pc:08X}u)) return;\n'
        prompt_call = f'    if (ps2::at1_input_prompts::observe(c, 0x{pc:08X}u)) return;\n'
        if pc in (profile.address('ui.measure.begin'), profile.address('ui.draw.begin')):
            prompt_call = f'    if (ps2::at1_input_prompts::observe(c, 0x{pc:08X}u, ps2::at1_ui_text::prompt_source_identity(c, 0x{pc:08X}u))) return;\n'
            injection = ui_call + prompt_call
        elif pc in (profile.address('ui.measure.end'), profile.address('ui.draw.end')):
            injection = prompt_call + ui_call
        elif pc in prompt_hooks:
            injection = prompt_call
        else:
            injection = ui_call
        text = text.replace(label, label+injection, 1)
        if '#include "at1_input_prompts.hpp"\n' not in text:
            text = '#include "at1_input_prompts.hpp"\n'+text
        if '#include "at1_ui_text.hpp"\n' not in text:
            text = '#include "at1_ui_text.hpp"\n'+text
        transformed[name] = text.encode('utf-8')
    # Actual original System draw consumer, independent of RU being enabled.
    system_binding = system_widget_binding(profile, profile.validate(Path(elf).read_bytes()))
    system_span = next(s for s in profile.menu_evidence['source_spans'] if s['name'] == 'system_widget_values')
    system_unit = f"unit_{system_span['unit']}.cpp"
    begin, end = int(system_span['begin'], 16), int(system_span['end'], 16)
    label, end_label = f'L_{begin:08X}:\n', f'L_{end:08X}:\n'
    system_source = sources.get(system_unit, '')
    if system_source.count(label) != 1 or system_source.count(end_label) != 1:
        raise ValueError('missing/duplicate System widget preparation AOT body')
    original_body = system_source[system_source.index(label):system_source.index(end_label)]
    system_proof = profile.menu_evidence['system_menu']['native_widget_prepare']
    if sha(original_body.encode()) != system_proof['aot_sha256']:
        raise ValueError('System widget preparation complete AOT body drift')
    if any('at1_system_menu::' in source or 'at1_system_menu.hpp' in source for source in sources.values()):
        raise ValueError('System widget input already instrumented')
    system_call = '    if (ps2::at1_system_menu::prepare(c, at1_system_menu_binding)) return;\n'
    transformed[system_unit] = (system_widget_prefix(system_binding) +
        transformed[system_unit].decode().replace(label, label + system_call, 1)).encode()
    project = Path(__file__).resolve().parents[1]
    receipt = {'format': 'at1-ui-unit-output-v1', 'input': binding,
               'instrumenter_sha256': sha(Path(__file__).read_bytes()),
               'source_profile': {'id': profile.name, 'sha256': profile.profile_sha256,
                                  'path': UI_PROFILE_PATH.relative_to(project).as_posix(),
                                  'validator_sha256': sha((project/'tools/game_source_bindings.py').read_bytes())},
               'module_sources': {n: sha((project/n).read_bytes()) for n in
                                  ('native/at1_ui_text.cpp', 'native/at1_ui_text.hpp', 'native/at1_input_prompts.cpp', 'native/at1_input_prompts.hpp',
                                   'native/at1_system_menu.cpp', 'native/at1_system_menu.hpp')},
               'system_widgets': {'unit': system_unit, 'entry': f'{begin:08X}',
                                  'source_sha256': system_proof['source_sha256'],
                                  'aot_sha256': system_proof['aot_sha256'],
                                  'binding': system_binding,
                                  'binding_sha256': sha(json.dumps(system_binding, sort_keys=True).encode())},
               'hooks': {f'{pc:08X}': n for pc, n in sorted(targets.items()) if pc in hooks},
               'prompt_hooks': {f'{pc:08X}': n for pc, n in sorted(targets.items()) if pc in prompt_hooks},
               'delegated_metrics': [f'{pc:08X}' for pc in metrics],
               'delegated_copies': [f'{pc:08X}' for pc in copies],
               'files': {n: sha(b) for n, b in transformed.items()}}
    if check_profile_file and load_profile().profile_sha256 != profile.profile_sha256:
        raise ValueError('UI source profile changed during instrumentation')
    output.parent.mkdir(parents=True, exist_ok=True)
    output.mkdir()
    try:
        for n, b in transformed.items():
            with (output/n).open('xb') as f:
                f.write(b)
        (output/'at1-ui-instrumentation.json').write_text(json.dumps(receipt, indent=2)+'\n')
    except BaseException:
        shutil.rmtree(output)
        raise
    return receipt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('operation', choices=('snapshot', 'apply'))
    parser.add_argument('--input', type=Path, required=True)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--binding', type=Path, required=True)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    if args.operation == 'snapshot':
        if args.binding.exists():
            parser.error('refusing existing UI input snapshot')
        with args.binding.open('x') as f:
            json.dump(snapshot(args.input, args.elf), f, indent=2)
        print('UI input snapshot created')
    else:
        if args.output is None:
            parser.error('apply requires output')
        receipt = instrument(args.input, args.output, args.elf, load_json(args.binding, 4 << 20))
        print(json.dumps({'hooks': receipt['hooks'], 'delegated_metrics': receipt['delegated_metrics']}))


if __name__ == '__main__':
    main()
