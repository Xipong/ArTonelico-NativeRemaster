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
from compile_native_text_overlay import BINDING, load_json, exact_keys
from instrument_text_units import inventory
from game_source_bindings import UI_PROFILE_PATH, load_profile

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


def snapshot(folder, elf, *, profile=None):
    profile = active_profile(profile)
    data = Path(elf).read_bytes()
    profile.validate(data)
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
    project = Path(__file__).resolve().parents[1]
    receipt = {'format': 'at1-ui-unit-output-v1', 'input': binding,
               'instrumenter_sha256': sha(Path(__file__).read_bytes()),
               'source_profile': {'id': profile.name, 'sha256': profile.profile_sha256,
                                  'path': UI_PROFILE_PATH.relative_to(project).as_posix(),
                                  'validator_sha256': sha((project/'tools/game_source_bindings.py').read_bytes())},
               'module_sources': {n: sha((project/n).read_bytes()) for n in
                                  ('native/at1_ui_text.cpp', 'native/at1_ui_text.hpp', 'native/at1_input_prompts.cpp', 'native/at1_input_prompts.hpp')},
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
