#!/usr/bin/env python3
"""Fresh exact-retail EVD-choice AOT seams; compose AFTER text/wide/fastboot.

instrument(input, output, elf, binding=None) -> source-bound receipt.
No original inputs, runtime, global pad or result/VM instructions are rewritten.
"""
from __future__ import annotations
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import shutil
import struct

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
ELF_SIZE = 9974324
UNIT_SHA256 = {
    'unit_0007.cpp': {'18d9161be631d24d2bd5c30e5f4937ea8fecb7ace482be49b85b33bfdc1b1ce6'},
    # Exact raw body, or that body plus the reviewed text choice-entry guard.
    'unit_0022.cpp': {'e4956b2622db88969c6a1ad2d888731baecbde80428addfe9d7ee2ecbfcd4e09',
                      'a764467ae2c984cc1df9c307f988659a8adb01e2fabd93575d1dd4673d8b0b88'},
    'unit_0023.cpp': {'34fe0f5c20007c673bacbd5356c836d0a0040398d18b883d33b83992d2cb6c61'},
    # Only these TWO complete bodies: raw translator, or existing text seams.
    'unit_0025.cpp': {'fb12cd18c75630410de89a7fe745e279ef90dcd6f8ede453bdc4cf921967d429',
                      '32db89695e10db35904e1e556e3752423fee947b139e7096c121976e868203bf'},
    'unit_006F.cpp': {'5e76b8bcfd347ef916f0d7d109cac5f134508285d05dc43959caa5068d33d58e'},
}
WORDS = {0x18bdd0: 0x27bdffb0, 0x18be00: 0x908f0456,
         0x18c048: 0xa2200456, 0x18c080: 0xa2200456, 0x18c0a8: 0xdfb00000,
         0x2bee10: 0xdfb00010, 0x11e830: 0x27bdfff0,
         0x11e86c: 0x3c0f00ae, 0x11e870: 0x8defea30, 0x11e874: 0x31ef2000,
         0x195d74: 0x27bdfed0}
LABELS = {
    0x18bdd0: ('unit_0022.cpp', '    set32(c.r[29], c.r[29].w[0] - 80u);\n'),
    0x18c0a8: ('unit_0023.cpp', '    c.r[16].d[0] = ld64((c.r[29].w[0]));\n'),
    0x2bee10: ('unit_006F.cpp', '    c.r[16].d[0] = ld64((c.r[29].w[0] + 16u));\n'),
    0x195d74: ('unit_0025.cpp', '    set32(c.r[29], c.r[29].w[0] - 304u);\n'),
}
READ_PREFIX = '    c.r[15].sd[0] = static_cast<std::int32_t>(0x00AE0000u);\n'
READ = '    set32(c.r[15], ld32((c.r[15].w[0] - 5584u)));\n'
AND = '    c.r[15].d[0] = c.r[15].d[0] & 8192ull;\n'
RAM = 'std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize)'
MUTABLE_RAM = 'std::span<std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize)'
SESSION = 'ps2::at1_pointer::session()'
INCLUDE = '#include "at1_pointer_runtime.hpp"\n'
RECEIPT_NAME = 'at1-pointer-instrumentation.json'
DESKTOP_SESSION = 'ps2::at1_desktop_pointer::session()'
DESKTOP_INCLUDE = '#include "at1_desktop_pointer.hpp"\n'

def desktop_selector_read(method, operand):
    return f'{DESKTOP_SESSION}.{method}(c, {operand})'

MENU_LABELS = {
    0x2bec78: ('unit_006F.cpp', '    set32(c.r[29], c.r[29].w[0] - 96u);\n'),
    0x2bec40: ('unit_006F.cpp', '    set32(c.r[29], c.r[29].w[0] - 16u);\n'),
    0x2bf4ec: ('unit_006F.cpp', '    c.r[12].d[0] = 0ull | 44848ull;\n'),
    0x2bf064: ('unit_006F.cpp', '    set32(c.r[29], c.r[29].w[0] - 32u);\n'),
    0x2bf544: ('unit_006F.cpp', '    c.budget -= 2;\n'),
    0x2bf5b0: ('unit_006F.cpp', '    set32(c.r[15], 0u + 1u);\n'),
    0x2bf5dc: ('unit_006F.cpp', '    c.r[16].d[0] = c.r[2].d[0] + 0ull;\n'),
    0x2bf6ac: ('unit_006F.cpp', '    c.budget -= 2;\n'),
    0x2bf6cc: ('unit_006F.cpp', '    set32(c.r[13], c.r[12].w[0] + c.r[29].w[0]);\n'),
}
MENU_WORDS = {0x2bec78:0x27bdffa0, 0x2bec40:0x27bdfff0,0x2bf4ec:0x340caf30, 0x2bf064:0x27bdffe0, 0x2bf544:0x5600000a,
              0x2bf5b0:0x240f0001, 0x2bf5dc:0x0040802d, 0x2bf6ac:0x0c042162,
              0x2bf6cc:0x019d6821}
# Independent field-only hooks in two untouched translator units. Whole
# current units are authenticated before even opt-in hooks are inserted.
FIELD_UNITS = {
    'unit_0026.cpp': ('53106ecfb500faed7449154091949ea020188ee4150cb0fd4e0172d0f8a44651',
                      {0x199758: 0xd9f60020, 0x198fe0: 0x0c041ad4}),
    'unit_0030.cpp': ('d909a16d6d746e0607a147eafe6e500b26e5c39a72938d0ff12cd48b44f81441',
                      {0x1c0eb4: 0x27bdff90, 0x1c1548: 0x0282a025, 0x1c15a4: 0x262f0560}),
}


FIELD_CAMERA_UNIT = 'unit_0026.cpp'
FIELD_CAMERA_BEGIN, FIELD_CAMERA_END = 'L_00199650:\n', 'L_00199754:\n'
FIELD_CAMERA_INCLUDE = '#include "at1_qmap_atlas.hpp"\n'
FIELD_CAMERA_CALL = '    ps2::at1_qmap_atlas::prepare_field_world_camera(c);\n'


def instrument_field(files, data):
    result, hooks = {}, {}
    for name, (digest, sites) in FIELD_UNITS.items():
        original = files.get(name)
        if original is None or sha(original) != digest:
            raise ValueError('pinned field AOT source drift: ' + name)
        text = original.decode()
        for pc, word in sites.items():
            if struct.unpack_from('<I', data, pc-0xff000)[0] != word:
                raise ValueError(f'original field instruction drift {pc:08X}')
            label = f'L_{pc:08X}:\n'
            if text.count(label) != 1:
                raise ValueError('field direct label drift: ' + label.strip())
            hook = f'    {DESKTOP_SESSION}.field_observe(c, 0x{pc:08X}u);\n'
            text = text.replace(label,label+hook,1)
            hooks[f'{pc:08X}']={'unit':name,'placement':'pre_direct_field_label','word':f'{word:08X}'}
        if name == FIELD_CAMERA_UNIT:
            if (text.count(FIELD_CAMERA_BEGIN) != 1 or text.count(FIELD_CAMERA_END) != 1 or
                    text.count('case 175u: goto L_00199650;') != 1):
                raise ValueError('ordinary field camera producer drift')
            begin, end = text.index(FIELD_CAMERA_BEGIN)+len(FIELD_CAMERA_BEGIN), text.index(FIELD_CAMERA_END)
            if end <= begin:
                raise ValueError('ordinary field camera producer order drift')
            text = FIELD_CAMERA_INCLUDE+text[:begin]+FIELD_CAMERA_CALL+text[end:]
            hooks['00199650']={'unit':name,'placement':'native_field_world_camera_producer','end':'00199754'}
        result[name]=(DESKTOP_INCLUDE+text).encode()
    return result,hooks


def _input_source_profiles():
    # This producer historically supports spec_from_file_location without adding
    # its directory to sys.path. Load the adjacent manifest, not a global module.
    script = Path(__file__).with_name('input_source_profiles.py')
    if not script.is_file() or script.is_symlink():
        raise ValueError('input source profile helper missing/symlink')
    spec = importlib.util.spec_from_file_location('_at1_pointer_source_profiles', script)
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper


_INPUT_SOURCE_PROFILES = _input_source_profiles()
EVD_SOURCES = _INPUT_SOURCE_PROFILES.EVD_SOURCES
DESKTOP_SOURCES = _INPUT_SOURCE_PROFILES.DESKTOP_SOURCES


def sha(data):
    return hashlib.sha256(data).hexdigest()


def plain_path(path):
    """Reject symlinks in every supplied component, even nonexistent output."""
    path = Path(path).absolute()
    if any(p.is_symlink() for p in (path, *path.parents)):
        raise ValueError('symlink path refused: ' + str(path))
    return path


def read_inputs(folder):
    folder = plain_path(folder)
    if not folder.is_dir():
        raise ValueError('input must be a real generated directory')
    files = {}
    for path in sorted(folder.iterdir()):
        if path.is_symlink() or not path.is_file():
            raise ValueError('generated input symlink/subdirectory refused')
        if path.stat().st_size > 16 << 20:
            raise ValueError('generated file size bound')
        files[path.name] = path.read_bytes()
        if len(files) > 4096:
            raise ValueError('generated file count bound')
    if 'units.hpp' not in files or not any(re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', n) for n in files):
        raise ValueError('missing generated units.hpp/unit sources')
    return files


def elf_binding(elf):
    elf = plain_path(elf)
    if not elf.is_file() or elf.stat().st_size != ELF_SIZE:
        raise ValueError('unsupported actual ELF SHA-256/size')
    data = elf.read_bytes()
    if sha(data) != ELF_SHA256:
        raise ValueError('unsupported actual ELF SHA-256/size')
    phoff = struct.unpack_from('<I', data, 28)[0]
    if phoff > len(data) - 32 or struct.unpack_from('<8I', data, phoff) != (
            1, 0x1000, 0x100000, 0x100000, 9938616, 12745834, 7, 4096):
        raise ValueError('ELF PT_LOAD mapping drift')
    for pc, word in WORDS.items():
        if struct.unpack_from('<I', data, pc - 0xff000)[0] != word:
            raise ValueError(f'original instruction drift {pc:08X}')
    return {'sha256': sha(data), 'size': len(data),
            'words': {f'{pc:08X}': f'{w:08X}' for pc, w in sorted(WORDS.items())}}


def sites(files):
    texts = {n: b.decode('utf-8') for n, b in files.items() if n.endswith(('.cpp', '.hpp'))}
    if RECEIPT_NAME in files or any('at1_pointer' in t for t in texts.values()):
        raise ValueError('input already pointer-instrumented')
    hooks = {}
    for pc, (owner, first) in LABELS.items():
        label = f'L_{pc:08X}:\n'
        hits = [(n, m.end()) for n, t in texts.items() if label in t
                for m in re.finditer('^'+label, t, re.M)]
        if len(hits) != 1 or hits[0][0] != owner:
            raise ValueError('missing/duplicate/wrong-owner hook label: '+label.strip())
        tail = texts[owner][hits[0][1]:]
        if pc in (0x195d74, 0x18bdd0):
            tail = tail.removeprefix(f'    if (ps2::at1_text::observe(c, 0x{pc:08X}u)) return;\n')
        if not tail.startswith(first):
            raise ValueError('hook first instruction drift: '+label.strip())
        hooks[f'{pc:08X}'] = {'unit': owner, 'placement': 'pre_direct_label',
                              'statement_sha256': sha(first.encode())}
    text = texts.get('unit_0007.cpp', '')
    body = text[text.index('L_0011E830:\n'):text.index('L_0011E8C0:\n')]
    anchor = READ_PREFIX + READ + AND
    if body.count(anchor) != 1:
        raise ValueError('exact selector pressed load/AND drift')
    # Inline 11e870 is NOT a dispatch label. Pin its exact enclosing block/body.
    if re.search(r'^L_0011E870:', '\n'.join(texts.values()), re.M):
        raise ValueError('unsupported separate pressed-read label')
    hooks['0011E870'] = {'unit': 'unit_0007.cpp', 'placement': 'local_load_operand_before_original_AND_2000',
                         'statement_sha256': sha(anchor.encode())}
    for name, allowed in UNIT_SHA256.items():
        if name not in files or sha(files[name]) not in allowed:
            raise ValueError('pinned generated unit SHA-256 drift: '+name)
    return dict(sorted(hooks.items()))


def input_binding(files, elf):
    return {'format': 'at1-pointer-unit-input-v1', 'elf': elf_binding(elf),
            'files': {n: sha(b) for n, b in files.items()}, 'hooks': sites(files)}


def snapshot(folder, elf):
    return input_binding(read_inputs(folder), elf)


def call(pc):
    return f'    {SESSION}.before_instruction(c, 0x{pc:08X}u, {RAM});\n'


def instrument(folder, output, elf, binding=None, *, desktop_modal=False):
    folder, output = plain_path(folder), plain_path(output)
    if output.exists():
        raise ValueError('refusing existing output; supply fresh OWNED generated destination')
    if output.resolve().is_relative_to(folder.resolve()) or folder.resolve().is_relative_to(output.resolve()):
        raise ValueError('input/output overlap')
    files = read_inputs(folder)
    actual = input_binding(files, elf)
    if binding is not None and binding != actual:
        raise ValueError('source/generated input hash binding drift')
    transformed = dict(files)
    desktop_hooks = {}
    if desktop_modal:
        # Compose the proven dialogue transform, then authenticate its ENTIRE
        # generated bodies before redirecting callbacks to the common owner.
        import instrument_dialogue_pointer_units as dialogue
        data = plain_path(elf).read_bytes()
        for pc, word in MENU_WORDS.items():
            if struct.unpack_from('<I', data, pc-0xff000)[0] != word:
                raise ValueError(f'original main-menu instruction drift {pc:08X}')
        for name in dialogue.UNIT_SHA256:
            # Reverse the redirect to reconstruct the exact accepted upstream
            # transform, then reverse upstream's known insertions, not arbitrary C++.
            current = files[name].decode()
            raw = current.removeprefix(dialogue.INCLUDE)
            raw = raw.replace(f'    set32(c.r[15], {dialogue.NAMESPACE}.pressed_read(c, {dialogue.RAM}, ld32((c.r[15].w[0] - 5584u))));\n', dialogue.READ)
            raw = re.sub(r'^    '+re.escape(dialogue.NAMESPACE)+r'\.(?:before_draw|after_draw|finish_balloon|native_lifetime)\([^;\n]+\);\n', '', raw, flags=re.M)
            raw = re.sub(re.escape(dialogue.NAMESPACE)+r'\.native_lifetime\([^;]+; ', '', raw)
            expected = dialogue.transform_unit(name, raw)
            if current != expected:
                raise ValueError('exact composed dialogue body drift: '+name)
            transformed[name] = current.replace(dialogue.INCLUDE, DESKTOP_INCLUDE + dialogue.GUEST_RAM_INCLUDE, 1).replace(dialogue.NAMESPACE, DESKTOP_SESSION).encode()
        for pc, (name, first) in MENU_LABELS.items():
            anchor=f'L_{pc:08X}:\n'+first
            text=transformed[name].decode()
            if text.count(anchor)!=1:
                raise ValueError('main-menu direct lifetime seam drift')
            transformed[name]=text.replace(anchor,f'L_{pc:08X}:\n'+call(pc).replace(SESSION,DESKTOP_SESSION)+first,1).encode()
            desktop_hooks[f'{pc:08X}']={'unit':name,'placement':'pre_direct_native_lifetime_label',
                                      'word':f'{MENU_WORDS[pc]:08X}'}
        field_transformed, field_hooks = instrument_field(files,data)
        transformed.update(field_transformed)
        desktop_hooks.update(field_hooks)
    for pc, (name, _) in LABELS.items():
        text = transformed[name].decode()
        label = f'L_{pc:08X}:\n'
        transformed[name] = text.replace(label, label+call(pc), 1).encode()
    text = transformed['unit_0007.cpp'].decode()
    # The original ld32 still executes, with unchanged address and all subsequent
    # guest AND/branch/delay/budget/permission/return instructions intact.
    operand = 'ld32((c.r[15].w[0] - 5584u))'
    read = (desktop_selector_read('selector_pressed', operand) if desktop_modal else
            f'{SESSION}.selector_pressed(c, {MUTABLE_RAM}, {operand})')
    replacement = f'    set32(c.r[15], {read});\n'
    text = text.replace(READ_PREFIX+READ+AND, READ_PREFIX+replacement+AND, 1)
    transformed['unit_0007.cpp'] = text.encode()
    for name in UNIT_SHA256:
        transformed[name] = INCLUDE.encode()+transformed[name]
    if desktop_modal:
        for name in UNIT_SHA256:
            transformed[name] = transformed[name].replace(INCLUDE.encode(), DESKTOP_INCLUDE.encode(), 1).replace(SESSION.encode(), DESKTOP_SESSION.encode())
    project = Path(__file__).resolve().parents[1]
    receipt = {'format': 'at1-pointer-unit-output-v1', 'input': actual,
               'instrumenter_sha256': sha(Path(__file__).read_bytes()),
               'adapter_sources': {n: sha((project/n).read_bytes()) for n in (DESKTOP_SOURCES if desktop_modal else EVD_SOURCES)},
               'desktop_modal': desktop_modal,
               'hooks': dict(actual['hooks'], **desktop_hooks), 'files': {n: sha(b) for n, b in transformed.items()}}
    if files != read_inputs(folder):
        raise ValueError('generated input changed during bound copy')
    output.parent.mkdir(parents=True, exist_ok=True)
    output.mkdir()
    try:
        for name, data in transformed.items():
            with (output/name).open('xb') as stream:
                stream.write(data)
        with (output/RECEIPT_NAME).open('x', encoding='utf-8') as stream:
            json.dump(receipt, stream, indent=2)
            stream.write('\n')
    except BaseException:
        shutil.rmtree(output)
        raise
    return receipt


def load_binding(path):
    path = plain_path(path)
    if path.stat().st_size > 4 << 20:
        raise ValueError('binding size bound')

    def unique(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError('duplicate binding key: ' + key)
            result[key] = value
        return result

    return json.loads(path.read_text(encoding='utf-8'), object_pairs_hook=unique,
                      parse_constant=lambda v: (_ for _ in ()).throw(ValueError('invalid JSON constant: ' + v)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('operation', choices=('snapshot', 'apply'))
    parser.add_argument('--input', type=Path, required=True)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--binding', type=Path)
    parser.add_argument('--output', type=Path)
    parser.add_argument('--desktop-modal', action='store_true', help='requires proven dialogue-instrumented input; adds native main-menu lifetimes and unified routing')
    args = parser.parse_args()
    binding = plain_path(args.binding) if args.binding else None
    if binding is not None and binding.resolve().is_relative_to(plain_path(args.input).resolve()):
        parser.error('binding must be outside input')
    if args.operation == 'snapshot':
        if binding is None:
            parser.error('snapshot requires --binding')
        result = snapshot(args.input, args.elf)
        with binding.open('x', encoding='utf-8') as stream:
            json.dump(result, stream, indent=2)
            stream.write('\n')
    else:
        if args.output is None:
            parser.error('apply requires --output')
        instrument(args.input, args.output, args.elf, load_binding(binding) if binding else None, desktop_modal=args.desktop_modal)


if __name__ == '__main__':
    main()




