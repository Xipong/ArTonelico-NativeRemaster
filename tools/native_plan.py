"""Retail native calls, expressed at decoded guest instructions and ABI values."""
from pathlib import Path
import os
import subprocess
import tempfile

from aot_stage import ELF_VMA_BIAS, FileInventory, file_hashes, plain_path, read_inputs, retail_elf_binding, sha


GENERATED_STAGES = ('fastboot', 'text', 'dialogue_pointer', 'pointer', 'recipe_pointer', 'battle_pointer',
                    'controller', 'card', 'movie_file', 'ui_text', 'name_text', 'audio', 'texture_label', 'save_backgrounds',
                    'widescreen', 'menu_keyboard', 'fmv')
PLAN_SOURCES = ('tools/native_plan.py', 'tools/native_input_plan.py', 'tools/native_service_plan.py',
                'tools/native_ui_plan.py', 'tools/native_audio_plan.py', 'tools/native_visual_plan.py', 'tools/native_resource_plan.py', 'tools/native_field_plan.py', 'tools/native_battle_plan.py',
                'tools/native_graphics_plan.py', 'tools/native_scene_plan.py', 'tools/native_screen_plan.py', 'tools/native_effect_plan.py')
TEXT_WORDS = {
    0x195d74: 0x27bdfed0, 0x196014: 0x24020001, 0x1321d4: 0x01cf7021,
    0x132cd8: 0x01af6821, 0x13f2e8: 0xae300040, 0x13f444: 0x27bdffe0,
    0x131440: 0x27bdffe0, 0x18bdd0: 0x27bdffb0, 0x1401e0: 0x02c0202d,
}
# Each decoded instruction names its owners directly, in execution order, so no
# shared PC dispatch runs on the per-glyph metric or leaf paths. Every callee
# returns true only after completing its source instruction (131440 alone).
TEXT_CORE, TEXT_UI = 'at1_text_overlay.hpp', 'at1_ui_text.hpp'
TEXT_CALLEES = {
    0x195d74: ((TEXT_CORE, 'ps2::at1_text::parser_entry'),),
    0x196014: ((TEXT_CORE, 'ps2::at1_text::parser_complete'),),
    0x1321d4: ((TEXT_UI, 'ps2::at1_ui_text::metric', 'pc'), (TEXT_CORE, 'ps2::at1_text::metric_advance', 'pc')),
    0x132cd8: ((TEXT_UI, 'ps2::at1_ui_text::metric', 'pc'), (TEXT_CORE, 'ps2::at1_text::metric_advance', 'pc')),
    0x13f2e8: ((TEXT_CORE, 'ps2::at1_text::retire_dialogue_slot'), (TEXT_UI, 'ps2::at1_ui_text::copied_dialogue'),
               (TEXT_CORE, 'ps2::at1_text::publish_dialogue')),
    0x13f444: ((TEXT_CORE, 'ps2::at1_text::select_dialogue'),),
    0x131440: ((TEXT_CORE, 'ps2::at1_text::glyph_leaf'),),
    0x18bdd0: ((TEXT_CORE, 'ps2::at1_text::translate_choices'),),
    0x1401e0: ((TEXT_CORE, 'ps2::at1_text::fit_dialogue_balloon'),),
}
assert TEXT_CALLEES.keys() == TEXT_WORDS.keys()
FASTBOOT_WORDS = {
    0x14c8bc: 0x27bdfff0, 0x14cfe4: 0x27bdfe30, 0x14d05c: 0xdfb001b0,
    0x2d37d4: 0x0c05322f, 0x2d37d8: 0x24040023,
    0x14ceec: 0x15e0000b, 0x14cefc: 0x31ef0008, 0x14cf00: 0x11e00007,
    0x14cf08: 0x838f8ffc, 0x14cf10: 0x24020002, 0x14d02c: 0x0c053381,
    0x14d034: 0x14400007, 0x14d054: 0x0c0533cc, 0x59255c: 0x00990910,
    0x305ca8: 0x3c1000d1, 0x305cac: 0x0c053381, 0x305cb0: 0x26047710,
    0x305cb4: 0x50400004, 0x305cbc: 0x0c0c1735, 0x305cc0: 0x26047710,
    0x305cfc: 0x0c0533cc, 0x305d04: 0xae1101a8,
}


class NativePlan:
    def __init__(self):
        self.assets = {}
        self.events = []
        self.ranges = []
        self.feature_events = []
        self.feature_ranges = []

    def add(self, event, *, first=False):
        at = next((index for index, previous in enumerate(self.events)
                   if previous[:2] == event[:2]), len(self.events)) if first else len(self.events)
        self.events.insert(at, event)
        self.feature_events.append(event)

    def before(self, pc, word, header, callee, *arguments, result='continue', first=False, when=None):
        if when is not None:
            register, value = when
            arguments += (f'when:{register}:{value:08X}',)
        self.add(('before', f'{pc:08X}', f'{word:08X}', header, callee, result, *arguments), first=first)

    def after(self, pc, word, header, callee, *arguments, result='continue'):
        self.add(('after', f'{pc:08X}', f'{word:08X}', header, callee, result, *arguments))

    def load(self, pc, word, header, callee, *arguments):
        self.add(('load', f'{pc:08X}', f'{word:08X}', header, callee, 'value', *arguments))

    def branch(self, pc, word, header, callee, *arguments, invert=False):
        self.add(('branch', f'{pc:08X}', f'{word:08X}', header, callee,
                  'not_value' if invert else 'value', *arguments))

    def instruction(self, pc, word, header, callee, *arguments, result='continue'):
        self.add(('instruction', f'{pc:08X}', f'{word:08X}', header, callee, result, *arguments))

    def discard(self, pc, word):
        self.add(('discard', f'{pc:08X}', f'{word:08X}'))

    def call(self, pc, word, header, callee, *arguments):
        self.add(('call', f'{pc:08X}', f'{word:08X}', header, callee, 'continue', *arguments))

    def scope(self, pc, word, header, callee, *arguments):
        # The final callable runs the source call or backward-edge preemption.
        # It returns true only when execution can continue in this scope.
        self.add(('scope', f'{pc:08X}', f'{word:08X}', header, callee, 'continue', *arguments))

    def include(self, pc, word, header):
        self.add(('include', f'{pc:08X}', f'{word:08X}', header))

    def own(self, pc, end, word, header, callee, *arguments, result='return', budget=0):
        if budget:
            arguments += (f'budget:{budget}',)
        self.add(('owner', f'{pc:08X}', f'{word:08X}', header, callee, result,
                  *arguments, f'end:{end:08X}'))
        self.feature_ranges.append(('owner', f'{pc:08X}', f'{end:08X}', 'owner'))

    def retire(self, pc, end, *, retired='remove'):
        region = ('range', f'{pc:08X}', f'{end:08X}', retired)
        self.ranges.append(region)
        self.feature_ranges.append(region)

    def entry(self, pc, word, header, callee, *arguments, result='return', budget=0):
        if budget:
            arguments += (f'budget:{budget}',)
        self.add(('replace', f'{pc:08X}', f'{word:08X}', header, callee, result, *arguments))

    def replace(self, pc, end, word, header, callee, *arguments, result='return', retired='trap', budget=0):
        self.retire(pc, end, retired=retired)
        self.entry(pc, word, header, callee, *arguments, result=result, budget=budget)

    def alias(self, pc, word, target):
        self.add(('alias', f'{pc:08X}', f'{word:08X}', f'{target:08X}'))

    def skip(self, pc, end, word, target, *, retired='trap', budget=0):
        self.retire(pc, end, retired=retired)
        self.add(('transfer', f'{pc:08X}', f'{word:08X}', f'{target:08X}',
                  *((f'budget:{budget}',) if budget else ())))

    def encode(self):
        # The guest RAM view is a game provider. Declare it through the same
        # per-unit include contract as every other binding in this plan.
        views = dict.fromkeys(('include', event[1], event[2], 'at1_guest_source_ram.hpp')
                              for event in self.events
                              if 'source_ram' in event[6:] or 'writable_source_ram' in event[6:])
        return ('at1-native-plan-v1\n' + ''.join('\t'.join(event) + '\n'
                                                for event in (*self.ranges, *views, *self.events))).encode()


def fastboot(plan, image):
    binding = retail_elf_binding(image, FASTBOOT_WORDS)
    opening = b'movie/AT_OP01.sfd\0'
    offset = 0x990910 - ELF_VMA_BIAS
    if image[offset:offset + len(opening)] != opening:
        raise ValueError('title-opening filename witness drift')
    pcs = (0x14c8bc, 0x14cf00, 0x14cfe4, 0x14d05c)
    for pc in pcs:
        plan.before(pc, FASTBOOT_WORDS[pc], 'at1_fastboot.hpp',
                    'ps2::at1_fastboot::session().before_instruction', 'cpu', 'pc', 'source_ram')
    return {'elf': binding, 'opening_sha256': sha(opening)}


def text(plan, image):
    # return_true keeps the decoder's cycle flush before every owner call.
    for pc, word in TEXT_WORDS.items():
        for header, callee, *arguments in TEXT_CALLEES[pc]:
            plan.before(pc, word, header, callee, 'cpu', *arguments, result='return_true')
    plan.before(0x119f54, 0x01b56823, 'at1_font_source.hpp',
                'ps2::at1_font_source::split_hymmnos', 'cpu')
    return {'elf': retail_elf_binding(image, {**TEXT_WORDS, 0x119f54: 0x01b56823})}


def plan_for(modes, image, *, stages):
    from native_input_plan import dialogue, pointer, recipe, battle, DIALOGUE_WORDS
    plan, records = NativePlan(), {}
    for mode in modes:
        plan.feature_events, plan.feature_ranges = [], []
        if mode == 'fastboot':
            record = fastboot(plan, image)
        elif mode == 'text':
            record = text(plan, image)
        elif mode == 'dialogue_pointer':
            desktop = 'pointer' in stages
            dialogue(plan, desktop_modal=desktop)
            record = {'elf': retail_elf_binding(image, DIALOGUE_WORDS), 'desktop_modal': desktop}
        elif mode == 'menu_keyboard':
            from native_ui_plan import menu
            record = menu(plan, image, stages=stages)
        elif mode == 'fmv':
            from native_service_plan import fmv
            fmv(plan, image)
            words = {int(event[1], 16): int(event[2], 16) for event in plan.feature_events}
            record = {'elf': retail_elf_binding(image, words)}
        elif mode in ('pointer', 'recipe_pointer', 'battle_pointer'):
            desktop = 'pointer' in stages
            features = {'pointer': pointer, 'recipe_pointer': recipe, 'battle_pointer': battle}
            features[mode](plan, image, desktop_modal=desktop)
            words = {int(event[1], 16): int(event[2], 16) for event in plan.feature_events}
            record = {'elf': retail_elf_binding(image, words), 'desktop_modal': desktop}
        elif mode in ('controller', 'card', 'movie_file'):
            from native_service_plan import controller, card, movie_file
            {'controller': controller, 'card': card, 'movie_file': movie_file}[mode](plan, image)
            words = {int(event[1], 16): int(event[2], 16) for event in plan.feature_events}
            stem = {'controller': 'at1_native_controller', 'card': 'at1_card_service', 'movie_file': 'at1_movie_file'}[mode]
            project = Path(__file__).resolve().parents[1]
            sources = tuple('native/' + stem + suffix for suffix in ('.cpp', '.hpp'))
            record = {'elf': retail_elf_binding(image, words),
                      'module_sources': {name: sha((project / name).read_bytes()) for name in sources}}
        elif mode == 'ui_text':
            from native_ui_plan import ui
            record = ui(plan, image, stages=stages)
        elif mode == 'audio':
            from native_audio_plan import audio, AUDIO_ADAPTERS
            audio(plan, image)
            words = {int(event[1], 16): int(event[2], 16) for event in plan.feature_events}
            binding = retail_elf_binding(image, words)
            project = Path(__file__).resolve().parents[1]
            record = {'elf': binding, 'input': {'elf_sha256': binding['sha256']},
                      'adapter_sources': {name: sha((project / name).read_bytes()) for name in AUDIO_ADAPTERS}}
        elif mode == 'resource':
            from native_resource_plan import resource
            record = resource(plan, image)
            words = {int(event[1], 16): int(event[2], 16) for event in plan.feature_events}
            record['elf'] = retail_elf_binding(image, words)
        elif mode == 'name_text':
            from native_ui_plan import names
            record = names(plan, image)
        elif mode == 'texture_label':
            from native_ui_plan import labels
            record = labels(plan, image)
        elif mode == 'save_backgrounds':
            from native_ui_plan import save_backgrounds
            record = save_backgrounds(plan, image)
        elif mode == 'authored_effect':
            from native_effect_plan import effect_assets
            effect_assets(plan, image, stages=stages)
            words = {int(event[1], 16): int(event[2], 16) for event in plan.feature_events}
            record = {'elf': retail_elf_binding(image, words)}
        elif mode in ('screen', 'texture_readiness'):
            from native_screen_plan import screen, texture_readiness
            (screen if mode == 'screen' else texture_readiness)(plan, image)
            words = {int(event[1], 16): int(event[2], 16) for event in plan.feature_events}
            record = {'elf': retail_elf_binding(image, words)}
        elif mode == 'widescreen':
            from native_visual_plan import widescreen
            record = widescreen(plan, image, stages=stages)
        else:
            raise ValueError('unknown native plan: ' + mode)
        hooks = {}
        for event in plan.feature_events:
            if event[0] == 'include':
                hook = {'event': 'include', 'header': event[3]}
            elif event[0] == 'discard':
                hook = {'event': 'discard'}
            elif event[0] in ('transfer', 'alias'):
                hook = {'event': event[0], 'target': event[3], 'arguments': list(event[4:])}
            else:
                hook = {'event': event[0], 'callee': event[4], 'result': event[5], 'arguments': list(event[6:])}
            hooks[event[1]] = hook
        record.update(format='at1-native-plan-v1', hooks=hooks)
        if plan.feature_ranges:
            record['ranges'] = {region[1]: {'end': region[2], 'retired': region[3]}
                                for region in plan.feature_ranges}
        records[mode] = record
    encoded = plan.encode()
    plan_digest = sha(encoded)
    for record in records.values():
        record['plan_sha256'] = plan_digest
    return encoded, records, plan.assets


def generate_native(modes, original, provenance, elf, translator, entries, *, stages, run=None, cache=None):
    """Replay the admitted producer with a native plan; raw stays an independent oracle."""
    plan, receipts, assets = plan_for(modes, plain_path(elf).read_bytes(), stages=stages)
    instrumenter = sha(Path(__file__).read_bytes())
    for receipt in receipts.values():
        receipt['translator_sha256'] = provenance['inputs']['translator']
        receipt['instrumenter_sha256'] = instrumenter
    # The same decoder plan can target changed C++ consumers. Only the
    # emitted files are reusable. Bind them to this run's source witnesses.
    files, _ = _translation(original, provenance, elf, translator, entries, plan=plan,
                            assets=assets, run=run, cache=cache)
    return files, receipts


def verify_raw(original, provenance, elf, translator, entries, *, run=None, cache=None):
    """Prove the entire original inventory using its bound unmodified producer."""
    return _translation(original, provenance, elf, translator, entries, run=run, cache=cache)[1]


def _translation(original, provenance, elf, translator, entries, *, plan=None,
                 assets=None, run=None, cache=None):
    if (provenance.get('format') != 'at1-raw-ee-translation-v1' or
            provenance.get('files') != file_hashes(original)):
        raise ValueError('raw translation producer/inventory binding drift')
    mode = 'raw' if plan is None else 'native'
    if translator is None or entries is None:
        raise ValueError('native generation requires the admitted translator and entries')
    translator, entries = plain_path(translator), plain_path(entries)
    inputs = provenance['inputs']

    def identity():
        return {name: sha(path.read_bytes()) for name, path in
                (('translator', translator), ('entries', entries), ('elf', plain_path(elf)))}

    admitted = {name: inputs.get(name) for name in ('translator', 'entries', 'elf')}
    actual = identity()
    if actual != admitted:
        different = ', '.join(name for name in admitted if actual[name] != admitted[name])
        raise ValueError('native generation producer differs from admitted raw translator/entries/ELF: ' + different)
    flags = inputs.get('flags')
    if (not isinstance(flags, list) or any(not isinstance(flag, str) for flag in flags) or
            any(flag in ('--entries', '--out', '--native-plan', '--fixture-plan', '--raw-out') for flag in flags)):
        raise ValueError('native generation requires admitted translator flags')
    environment = {name: os.environ.get(name) for name in ('PS2_EE_COUNTDOWN', 'LD_LIBRARY_PATH', 'LD_PRELOAD')}
    if 'environment' in inputs and inputs['environment'] != environment:
        expected = inputs['environment']
        different = ', '.join(sorted(name for name in set(environment) | set(expected)
                                     if name not in environment or name not in expected or
                                     environment[name] != expected[name])) if isinstance(expected, dict) else 'receipt field'
        raise ValueError('native generation environment differs from admitted raw translator: ' + different)
    def produce():
        with tempfile.TemporaryDirectory(prefix='at1-' + mode + '-') as temporary:
            root = Path(temporary)
            output = root / 'generated'
            command = [str(translator), str(elf), '--entries', str(entries), *flags]
            if plan is not None:
                plan_path = root / 'native-plan.tsv'
                plan_path.write_bytes(plan)
                command += ['--native-plan', str(plan_path), '--raw-out', str(root / 'reference')]
            command += ['--out', str(output)]
            if run is None:
                result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
                if result.returncode:
                    raise ValueError('native generator failed: ' + result.stderr.decode(errors='replace'))
            else:
                run(command)
            reference = read_inputs(output if plan is None else root / 'reference')
            if entries.name in original:
                if entries.name in reference:
                    raise ValueError('raw producer entries collide with emitted inventory')
                reference[entries.name] = entries.read_bytes()
            if reference != original:
                raise ValueError('raw translation source authenticity drift')
            if plan is not None:
                del reference
                emitted = read_inputs(output)
        if plan is None:
            return original, {'format': 'at1-raw-source-proof-v1', 'inputs': inputs,
                              'files': file_hashes(original)}
        if set(emitted) != {name for name in original if name.endswith(('.cpp', '.hpp'))}:
            raise ValueError('native generation unit inventory differs from raw translation')
        if assets.keys() & emitted.keys() or any(Path(name).name != name or not name.endswith('.hpp') for name in assets):
            raise ValueError('native asset inventory conflicts with translation')
        return FileInventory({**original, **emitted, **assets}, previous=original), {}

    result = produce() if cache is None else cache.run(mode, original, produce,
        producer={'inputs': inputs, 'environment': environment, 'plan': sha(plan) if plan is not None else None,
                  'assets': {name: sha(data) for name, data in (assets or {}).items()}})
    if (identity() != admitted or
            environment != {name: os.environ.get(name) for name in environment}):
        raise ValueError('native generation producer changed during invocation')
    return result


def plan_rows_at(encoded, pc):
    """Select the actual wire rows, including the entry of a containing range."""
    rows = [line.split('\t') for line in encoded.decode('ascii').splitlines()[1:]]
    starts = {int(row[1], 16) for row in rows
              if row[0] == 'range' and int(row[1], 16) <= pc < int(row[2], 16)}
    for row in rows:
        first = int(row[1], 16)
        if row[0] == 'range':
            selected = first <= pc < int(row[2], 16)
        elif row[0] == 'owner':
            selected = first <= pc < int(row[-1].removeprefix('end:'), 16)
        else:
            selected = first == pc or first in starts
        if selected:
            yield '\t'.join(row)


def main():
    import argparse
    from aot_stage import NATIVE_STAGES, require_retail_elf

    parser = argparse.ArgumentParser(description='Inspect decoded native plan ownership without generating C++; excludes later source transforms.')
    parser.add_argument('--pc', required=True, type=lambda value: int(value, 16),
                        help='guest instruction address in hexadecimal')
    parser.add_argument('--elf', type=Path,
                        default=Path(__file__).resolve().parents[1] / 'game-data/boot.elf')
    parser.add_argument('--through', choices=NATIVE_STAGES,
                        help='prefix of the production stage sequence (default: all stages)')
    args = parser.parse_args()
    stages = NATIVE_STAGES if args.through is None else NATIVE_STAGES[:NATIVE_STAGES.index(args.through) + 1]
    try:
        image = require_retail_elf(plain_path(args.elf).read_bytes())
        encoded, _, _ = plan_for(stages, image, stages=stages)
    except (OSError, ValueError) as error:
        parser.exit(2, f'{error}\n')
    rows = list(plan_rows_at(encoded, args.pc))
    if not rows:
        parser.exit(1, f'No decoded plan rows at {args.pc:08X}; later source transforms are not queried.\n')
    print('\n'.join(rows))


if __name__ == '__main__':
    main()
