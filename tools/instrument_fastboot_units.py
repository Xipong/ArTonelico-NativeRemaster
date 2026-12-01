#!/usr/bin/env python3
"""Copy source-bound JP AOT into FRESH output and add four direct fastboot seams.

API: instrument(input, output, elf, binding=None) -> receipt. Optional reviewed
snapshot/apply binding follows instrument_text_units.py; without a snapshot the
pinned ELF, unit hashes and exact statements still apply. Compose after text and
optionally widescreen instrumentation: all other files/bytes remain unchanged.
Only cold-boot host binding enables the process session. No input/runtime writes.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct

ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
ELF_SIZE = 9974324
# Proven retail-2f0a3fe2-text-ascii units. Neither text nor widescreen touches
# these units. Pin complete bodies, not a caller-supplied snapshot of arbitrary C++.
UNIT_SHA256 = {
    'unit_0013.cpp': '793cd929ef03f316d8622248045afe0a0c3c2207938d8ccceaf859ec432820e2',
    'unit_0074.cpp': '6cf57055e9119af872152248504048c804aceef1751639967303c62beab678ab',
    'unit_0081.cpp': '06939e62b13b74bcce6742a7e70ead805a8738e79fe90ea41028d56f60b4690b',
}
WORDS = {
    0x0014c8bc: 0x27bdfff0, 0x0014cfe4: 0x27bdfe30, 0x0014d05c: 0xdfb001b0,
    0x002d37d4: 0x0c05322f, 0x002d37d8: 0x24040023,
    0x0014ceec: 0x15e0000b, 0x0014cefc: 0x31ef0008, 0x0014cf00: 0x11e00007,
    0x0014cf08: 0x838f8ffc, 0x0014cf10: 0x24020002, 0x0014d02c: 0x0c053381,
    0x0014d034: 0x14400007, 0x0014d054: 0x0c0533cc, 0x0059255c: 0x00990910,
    # Async scenario caller and actual completion; already in the generated
    # graph. The only modified unit remains the shared poll's owner.
    0x00305ca8: 0x3c1000d1, 0x00305cac: 0x0c053381, 0x00305cb0: 0x26047710,
    0x00305cb4: 0x50400004, 0x00305cbc: 0x0c0c1735, 0x00305cc0: 0x26047710,
    0x00305cfc: 0x0c0533cc, 0x00305d04: 0xae1101a8,
}
OPENING_ADDRESS = 0x00990910
OPENING = b'movie/AT_OP01.sfd\0'
OWNER = 'unit_0013.cpp'
INCLUDE = '#include "at1_fastboot.hpp"\n'
# g_ram is an incomplete extern array, NOT a span/container. PS2_RAM from the
# actual ps2/memory.hpp also handles g_live_ram; always supply its explicit size.
RAM_SPAN = 'std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize)'
LABEL_FIRST = {
    0x0014c8bc: '    set32(c.r[29], c.r[29].w[0] - 16u);\n',
    0x0014cfe4: '    set32(c.r[29], c.r[29].w[0] - 464u);\n',
    0x0014d05c: '    c.r[16].d[0] = ld64((c.r[29].w[0] + 432u));\n',
}
ANDI = '    c.r[15].d[0] = c.r[15].d[0] & 8ull;\n'
BRANCH = ('    c.budget -= 5;\n'
          '    { const bool t = c.r[15].d[0] == 0ull; c.r[16].d[0] = ld64((c.r[29].w[0]));  if (t) { goto L_0014CF20; } }\n')
RECEIPT_NAME = 'at1-fastboot-instrumentation.json'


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
    if len(data) != ELF_SIZE or sha(data) != ELF_SHA256:
        raise ValueError('unsupported actual ELF SHA-256/size')
    phoff = struct.unpack_from('<I', data, 28)[0]
    # This VMA-to-offset mapping is valid ONLY for this proven file-backed load.
    if phoff > len(data) - 32 or struct.unpack_from('<8I', data, phoff) != (
            1, 0x1000, 0x100000, 0x100000, 9938616, 12745834, 7, 4096):
        raise ValueError('ELF PT_LOAD mapping drift')
    for pc, word in WORDS.items():
        if struct.unpack_from('<I', data, pc - 0xff000)[0] != word:
            raise ValueError(f'hook source instruction drift: {pc:08X}')
    offset = OPENING_ADDRESS - 0xff000
    if data[offset:offset + len(OPENING)] != OPENING:
        raise ValueError('title-opening filename witness drift')
    return {'sha256': sha(data), 'size': len(data),
            'words': {f'{pc:08X}': f'{word:08X}' for pc, word in sorted(WORDS.items())},
            'opening_address': f'{OPENING_ADDRESS:08X}', 'opening_sha256': sha(OPENING)}


def sites(files):
    texts = {n: b.decode('utf-8', errors='strict') for n, b in files.items() if n.endswith(('.cpp', '.hpp'))}
    if RECEIPT_NAME in files or any('at1_fastboot' in t for t in texts.values()):
        raise ValueError('input already fastboot-instrumented')

    def label_at(label, owner):
        hits = [(n, m.end()) for n, text in texts.items() if label in text
                for m in re.finditer(r'^' + re.escape(label) + r':\n', text, re.M)]
        if len(hits) != 1:
            raise ValueError('missing/duplicate hook label: ' + label)
        if hits[0][0] != owner:
            raise ValueError('unknown hook label owner: ' + label)
        return hits[0][1]

    hooks = {}
    for pc, first in LABEL_FIRST.items():
        label = f'L_{pc:08X}'
        at = label_at(label, OWNER)
        if not texts[OWNER][at:].startswith(first):
            raise ValueError('unknown hook first instruction: ' + label)
        hooks[f'{pc:08X}'] = {'unit': OWNER, 'label': label, 'placement': 'before_prologue_or_epilogue',
                            'statement_sha256': sha(first.encode())}
    begin = label_at('L_0014CED8', OWNER)
    end = label_at('L_0014CF1C', OWNER) - len('L_0014CF1C:\n')
    body = texts[OWNER][begin:end]
    if end < begin or re.search(r'^L_[0-9A-F]+:', body, re.M):
        raise ValueError('unknown Start basic-block boundaries')
    if any('L_0014CF00:' in text and re.search(r'^L_0014CF00:', text, re.M)
           for text in texts.values()):
        raise ValueError('Start branch must remain inline, not a separate label')
    if body.count(ANDI + BRANCH) != 1 or sum(t.count(ANDI + BRANCH) for t in texts.values()) != 1:
        raise ValueError('unknown/duplicate inline ANDI/branch/delay/budget witness')
    label_at('L_002D37D4', 'unit_0074.cpp')
    for name, digest in UNIT_SHA256.items():
        if name not in files or sha(files[name]) != digest:
            raise ValueError('pinned generated unit SHA-256 drift: ' + name)
    if not texts[OWNER].startswith('#include "units.hpp"\n'):
        raise ValueError('unknown generated include preamble')
    hooks['0014CF00'] = {'unit': OWNER, 'label': 'L_0014CED8', 'after': '0014CEFC',
                         'placement': 'inline_before_branch_condition_and_delay_slot',
                         'statement_sha256': sha((ANDI + BRANCH).encode())}
    return dict(sorted(hooks.items()))


def input_binding(files, elf):
    return {'format': 'at1-fastboot-unit-input-v1', 'elf': elf_binding(elf),
            'files': {n: sha(b) for n, b in files.items()}, 'hooks': sites(files)}


def snapshot(folder, elf):
    return input_binding(read_inputs(folder), elf)


def call(pc):
    return f'    ps2::at1_fastboot::session().before_instruction(c, 0x{pc:08X}u, {RAM_SPAN});\n'


def instrument(folder, output, elf, binding=None):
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
    text = files[OWNER].decode('utf-8')
    for pc in LABEL_FIRST:
        label = f'L_{pc:08X}:\n'
        text = text.replace(label, label + call(pc), 1)
    text = text.replace(ANDI + BRANCH, ANDI + call(0x0014cf00) + BRANCH, 1)
    transformed[OWNER] = (INCLUDE + text).encode('utf-8')
    project = Path(__file__).resolve().parents[1]
    receipt = {'format': 'at1-fastboot-unit-output-v1', 'input': actual,
               'instrumenter_sha256': sha(Path(__file__).read_bytes()),
               'adapter_sources': {n: sha((project / n).read_bytes()) for n in
                                   ('native/at1_fastboot.hpp', 'native/at1_fastboot.cpp')},
               'hooks': actual['hooks'], 'files': {n: sha(b) for n, b in transformed.items()}}
    if files != read_inputs(folder):
        raise ValueError('generated input changed during bound copy')
    output.parent.mkdir(parents=True, exist_ok=True)
    output.mkdir()  # exclusively ours, only after every validation passes
    try:
        for name, data in transformed.items():
            with (output / name).open('xb') as stream:
                stream.write(data)
        with (output / RECEIPT_NAME).open('x', encoding='utf-8') as stream:
            json.dump(receipt, stream, indent=2)
            stream.write('\n')
    except BaseException:
        shutil.rmtree(output)  # never delete an input or pre-existing destination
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
    args = parser.parse_args()
    binding = plain_path(args.binding) if args.binding is not None else None
    if binding is not None and binding.resolve().is_relative_to(plain_path(args.input).resolve()):
        parser.error('binding must be outside input')
    if args.operation == 'snapshot':
        if binding is None:
            parser.error('snapshot requires --binding')
        data = snapshot(args.input, args.elf)
        with binding.open('x', encoding='utf-8') as stream:
            json.dump(data, stream, indent=2)
            stream.write('\n')
        print('generated fastboot input snapshot created; review/bind before apply')
    else:
        if args.output is None:
            parser.error('apply requires --output')
        result = instrument(args.input, args.output, args.elf, load_binding(binding) if binding else None)
        print(json.dumps({'hooks': result['hooks'], 'output_files': len(result['files'])}))


if __name__ == '__main__':
    main()
