"""Read the flat, authenticated EE translation and publish one complete AOT stage."""
import argparse
from collections import deque
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import shutil
import struct
from types import MappingProxyType


def sha(data):
    return hashlib.sha256(data).hexdigest()


ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
ELF_SIZE = 9974324
ELF_VMA_BIAS = 0xff000
ELF_PT_LOAD = (1, 0x1000, 0x100000, 0x100000, 9938616, 12745834, 7, 4096)


def retail_elf_binding(data, words, *, invalid='unsupported actual ELF SHA-256/size',
                       mapping_error='ELF PT_LOAD mapping drift',
                       opcode_error='hook source instruction drift: {:08X}'):
    digest = sha(data)
    if len(data) != ELF_SIZE or digest != ELF_SHA256:
        raise ValueError(invalid)
    phoff = struct.unpack_from('<I', data, 28)[0]
    if phoff > len(data) - 32 or struct.unpack_from('<8I', data, phoff) != ELF_PT_LOAD:
        raise ValueError(mapping_error)
    for pc, word in words.items():
        if struct.unpack_from('<I', data, pc - ELF_VMA_BIAS)[0] != word:
            raise ValueError(opcode_error.format(pc))
    return {'sha256': digest, 'size': len(data),
            'words': {f'{pc:08X}': f'{word:08X}' for pc, word in sorted(words.items())}}


def plain_path(path):
    """Reject symlinks in every supplied component, even nonexistent output."""
    path = Path(path).absolute()
    if any(p.is_symlink() for p in (path, *path.parents)):
        raise ValueError('symlink path refused: ' + str(path))
    return path


def input_members(folder):
    folder = plain_path(folder)
    if not folder.is_dir():
        raise ValueError('input must be a real generated directory')
    members = sorted(folder.iterdir())
    if len(members) > 4096:
        raise ValueError('generated file count bound')
    for path in members:
        if path.is_symlink() or not path.is_file():
            raise ValueError('generated input symlink/subdirectory refused')
        if path.stat().st_size > 16 << 20:
            raise ValueError('generated file size bound')
    return members


def read_inputs(folder, *, require_header=True):
    members = input_members(folder)
    names = {path.name for path in members}
    if require_header and ('units.hpp' not in names or
                           not any(re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', n) for n in names)):
        raise ValueError('missing generated units.hpp/unit sources')
    return {path.name: path.read_bytes() for path in members}


def file_hashes(files):
    return {name: sha(data) for name, data in files.items()}


class AotStage:
    """One immutable predecessor, its changed units, and a fresh destination."""

    def __init__(self, folder, output, receipt, *, require_header=True):
        self.folder = plain_path(folder).resolve()
        self.output = plain_path(output).resolve()
        if self.output.exists():
            raise ValueError('existing output refused: fresh disjoint output required')
        if self.folder.is_relative_to(self.output) or self.output.is_relative_to(self.folder):
            raise ValueError('input/output overlap: fresh disjoint output required')
        self.receipt = receipt
        self.inputs = MappingProxyType(read_inputs(self.folder, require_header=require_header))
        if receipt in self.inputs:
            raise ValueError(f'AOT stage already applied: {receipt}')

    def output_hashes(self, files, input_hashes):
        # Inputs are immutable bytes. An unchanged member keeps the exact object
        # and its verified digest when a producer replaces the units it owns.
        return {name: input_hashes[name] if self.inputs.get(name) is data else sha(data)
                for name, data in files.items()}

    def publish_native(self, files, *, format_name, elf_sha256, producer, module_sources):
        before = file_hashes(self.inputs)
        return self.publish(files, {
            'format': format_name,
            'input': {'elf_sha256': elf_sha256, 'files': before},
            'instrumenter_sha256': sha(Path(producer).read_bytes()),
            'module_sources': module_sources,
            'files': self.output_hashes(files, before),
        })

    def publish(self, files, record):
        current = input_members(self.folder)
        if self.inputs.keys() != {path.name for path in current}:
            raise ValueError('generated input inventory changed during translation')
        for path in current:
            if self.inputs[path.name] != path.read_bytes():
                raise ValueError(f'generated input changed during translation: {path.name}')
        return publish(self.output, files, self.receipt, record)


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


def publish(output, files, receipt_name, receipt):
    """Claim a fresh directory, write its members, and roll back a partial stage."""
    output.mkdir(parents=True)
    try:
        for name, data in files.items():
            with (output / name).open('xb') as stream:
                stream.write(data)
        with (output / receipt_name).open('x', encoding='utf-8') as stream:
            json.dump(receipt, stream, indent=2)
            stream.write('\n')
    except BaseException:
        shutil.rmtree(output)
        raise
    return receipt


def source_block(text, first, last):
    """Select a complete half-open interval of labels, or the tail of a unit."""
    def position(pc):
        label = f'L_{pc:08X}:\n'
        if text.count(label) != 1:
            raise ValueError(f'missing or duplicate AOT label {pc:08X}')
        return text.index(label)

    begin = position(first)
    end = position(last) if last else text.rindex('\n}\n\n}')
    if end <= begin:
        raise ValueError(f'reversed AOT source span at {first:08X}')
    return text[begin:end]


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f'expected one source expression: {old[:100]!r}')
    return text.replace(old, new, 1)


def retired_labels(text, keep, statement, *, leading_newline=False, always=False):
    """Emit the existing source continuation labels in their original order."""
    prefix = '\n' if leading_newline else ''
    labels = ''.join(f'{prefix}L_{pc}:\n' for pc in
                     re.findall(r'^L_([0-9A-F]{8}):description, snapshot, instrument, *, binding_required=True):
    """Run the snapshot/apply interface shared by the retail AOT producers."""
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument('operation', choices=('snapshot', 'apply'))
    parser.add_argument('--input', type=Path, required=True)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--binding', type=Path, required=binding_required)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    binding = plain_path(args.binding) if args.binding else None
    if binding and binding.resolve().is_relative_to(plain_path(args.input).resolve()):
        parser.error('binding must be outside input')
    if args.operation == 'apply':
        if args.output is None:
            parser.error('apply requires --output')
        return instrument(args.input, args.output, args.elf, load_binding(binding) if binding else None)
    if binding is None:
        parser.error('snapshot requires --binding')
    record = snapshot(args.input, args.elf)
    with binding.open('x', encoding='utf-8') as stream:
        json.dump(record, stream, indent=2)
        stream.write('\n')
    return None


def load_sibling(owner, module):
    """Load a checked-out producer dependency relative to its caller."""
    path = Path(owner).with_name(module + '.py')
    if not path.is_file() or path.is_symlink():
        raise ValueError(f'missing or symlinked AOT dependency: {path.name}')
    spec = importlib.util.spec_from_file_location(module, path)
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper


def retail_word_sites(image, words, offset=0):
    """Find aligned words in the pinned Japanese retail image by guest address."""
    sites = {word: [] for word in words}
    data = memoryview(image)[offset:len(image) & ~3]
    for index, (word,) in enumerate(struct.iter_unpack('<I', data)):
        found = sites.get(word)
        if found is not None:
            found.append(0xFF000 + offset + index * 4)
    return sites


RETAIL_ADDRESS_ALIASES = (0, 0x20000000, 0x30000000, 0x80000000, 0xA0000000)


def verify_retail_callers(image, callers):
    """Check all J/JAL words and literal pointer aliases for retired SDK entries."""
    jumps = {(opcode << 26) | (pc >> 2) for pc in callers for opcode in (2, 3)}
    pointers = {pc | alias for pc in callers for alias in RETAIL_ADDRESS_ALIASES}
    sites = retail_word_sites(image, jumps | pointers)
    for pointer in pointers:
        if sites[pointer]:
            raise ValueError(f'indirect caller of retired entry {pointer:#x} at {sites[pointer][0]:#x}')
    for pc, expected in callers.items():
        direct = sites[0x08000000 | (pc >> 2)] + sites[0x0C000000 | (pc >> 2)]
        if tuple(sorted(direct)) != expected:
            raise ValueError(f'retail caller set changed at {pc:#x}')


def verify_retired_range(image, first, last, allowed):
    """Check J/JAL, nearby address-construction pairs and literal retail data pointers."""
    callers = {pc: [] for pc in allowed}
    high = [deque() for _ in range(32)]
    for offset, (word,) in enumerate(struct.iter_unpack('<I', memoryview(image)[0x1000:0x2E0560])):
        pc = 0x100000 + offset * 4
        op, rs, rt, low = word >> 26, (word >> 21) & 31, (word >> 16) & 31, word & 65535
        target = (word & 0x3FFFFFF) * 4
        if op in (2, 3) and first <= target < last:
            if target not in callers:
                raise ValueError(f'retired entry {target:#x} has an unexpected caller at {pc:#x}')
            callers[target].append(pc)
        if op == 15:
            high[rt].append((pc, low << 16))
        if op in (8, 9, 13, 24, 25):
            while high[rs] and high[rs][0][0] < pc - 1024:
                high[rs].popleft()
            for _, base in high[rs]:
                value = (base | low) if op == 13 else base + (low if low < 32768 else low - 65536)
                if first <= value & 0x1FFFFFFF < last:
                    raise ValueError(f'constructed pointer into retired range at {pc:#x}')
    if any(expected is not None and tuple(callers[pc]) != expected for pc, expected in allowed.items()):
        raise ValueError(f'retail caller set changed for retired range at {first:#x}')
    for (word,) in struct.iter_unpack('<I', memoryview(image)[0x2E7D30:0x97B6B8]):
        if first <= word & 0x1FFFFFFF < last:
            raise ValueError(f'retail data contains a pointer into retired range at {first:#x}')


def retail_code_references(code, base):
    """Yield (PC, address, direct jump) for branch targets and register-built pointers."""
    constants = {}
    for index, (word,) in enumerate(struct.iter_unpack('<I', code)):
        pc = base + index * 4
        op, rs, rt, low = word >> 26, (word >> 21) & 31, (word >> 16) & 31, word & 65535
        if op in (2, 3):
            yield pc, (word & 0x3FFFFFF) * 4, True
        if op == 15:
            constants[rt] = low << 16
        elif op in (9, 25, 13) and rs in constants:
            high = constants[rs]
            value = (high | low) if op == 13 else (high + (low if low < 32768 else low - 65536)) & 0xFFFFFFFF
            constants[rt] = value
            yield pc, value, False
        elif op not in (2, 3, 4, 5, 6, 7, 40, 41, 43, 44, 45, 46, 47, 55, 63):
            constants.pop((word >> 11) & 31 if op == 0 else rt, None)
        if op in (2, 3, 4, 5, 6, 7) or (op == 0 and word & 63 in (8, 9)):
            constants.clear()


def allocated_references(image):
    """Yield code references and literal words from file-backed SHF_ALLOC sections."""
    headers, = struct.unpack_from('<I', image, 32)
    stride, count = struct.unpack_from('<HH', image, 46)
    for index in range(count):
        _, kind, flags, base, offset, size, *_ = struct.unpack_from('<10I', image, headers + index * stride)
        if not flags & 2 or kind == 8:
            continue
        data = memoryview(image)[offset:offset + (size & ~3)]
        if flags & 4:
            for pc, value, _ in retail_code_references(data, base):
                yield pc, value, False
        else:
            for at, (word,) in enumerate(struct.iter_unpack('<I', data)):
                yield base + at * 4, word, True
, text, re.M)
                     if int(pc, 16) not in keep)
    return labels + (f'    {statement}\n' if labels or always else '')


def replace_retired_span(text, first, last, new, statement):
    old = source_block(text, first, last)
    keep = {int(pc, 16) for pc in re.findall(r'^L_([0-9A-F]{8}):description, snapshot, instrument, *, binding_required=True):
    """Run the snapshot/apply interface shared by the retail AOT producers."""
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument('operation', choices=('snapshot', 'apply'))
    parser.add_argument('--input', type=Path, required=True)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--binding', type=Path, required=binding_required)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    binding = plain_path(args.binding) if args.binding else None
    if binding and binding.resolve().is_relative_to(plain_path(args.input).resolve()):
        parser.error('binding must be outside input')
    if args.operation == 'apply':
        if args.output is None:
            parser.error('apply requires --output')
        return instrument(args.input, args.output, args.elf, load_binding(binding) if binding else None)
    if binding is None:
        parser.error('snapshot requires --binding')
    record = snapshot(args.input, args.elf)
    with binding.open('x', encoding='utf-8') as stream:
        json.dump(record, stream, indent=2)
        stream.write('\n')
    return None


def load_sibling(owner, module):
    """Load a checked-out producer dependency relative to its caller."""
    path = Path(owner).with_name(module + '.py')
    if not path.is_file() or path.is_symlink():
        raise ValueError(f'missing or symlinked AOT dependency: {path.name}')
    spec = importlib.util.spec_from_file_location(module, path)
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper


def retail_word_sites(image, words, offset=0):
    """Find aligned words in the pinned Japanese retail image by guest address."""
    sites = {word: [] for word in words}
    data = memoryview(image)[offset:len(image) & ~3]
    for index, (word,) in enumerate(struct.iter_unpack('<I', data)):
        found = sites.get(word)
        if found is not None:
            found.append(0xFF000 + offset + index * 4)
    return sites


RETAIL_ADDRESS_ALIASES = (0, 0x20000000, 0x30000000, 0x80000000, 0xA0000000)


def verify_retail_callers(image, callers):
    """Check all J/JAL words and literal pointer aliases for retired SDK entries."""
    jumps = {(opcode << 26) | (pc >> 2) for pc in callers for opcode in (2, 3)}
    pointers = {pc | alias for pc in callers for alias in RETAIL_ADDRESS_ALIASES}
    sites = retail_word_sites(image, jumps | pointers)
    for pointer in pointers:
        if sites[pointer]:
            raise ValueError(f'indirect caller of retired entry {pointer:#x} at {sites[pointer][0]:#x}')
    for pc, expected in callers.items():
        direct = sites[0x08000000 | (pc >> 2)] + sites[0x0C000000 | (pc >> 2)]
        if tuple(sorted(direct)) != expected:
            raise ValueError(f'retail caller set changed at {pc:#x}')


def verify_retired_range(image, first, last, allowed):
    """Check J/JAL, nearby address-construction pairs and literal retail data pointers."""
    callers = {pc: [] for pc in allowed}
    high = [deque() for _ in range(32)]
    for offset, (word,) in enumerate(struct.iter_unpack('<I', memoryview(image)[0x1000:0x2E0560])):
        pc = 0x100000 + offset * 4
        op, rs, rt, low = word >> 26, (word >> 21) & 31, (word >> 16) & 31, word & 65535
        target = (word & 0x3FFFFFF) * 4
        if op in (2, 3) and first <= target < last:
            if target not in callers:
                raise ValueError(f'retired entry {target:#x} has an unexpected caller at {pc:#x}')
            callers[target].append(pc)
        if op == 15:
            high[rt].append((pc, low << 16))
        if op in (8, 9, 13, 24, 25):
            while high[rs] and high[rs][0][0] < pc - 1024:
                high[rs].popleft()
            for _, base in high[rs]:
                value = (base | low) if op == 13 else base + (low if low < 32768 else low - 65536)
                if first <= value & 0x1FFFFFFF < last:
                    raise ValueError(f'constructed pointer into retired range at {pc:#x}')
    if any(expected is not None and tuple(callers[pc]) != expected for pc, expected in allowed.items()):
        raise ValueError(f'retail caller set changed for retired range at {first:#x}')
    for (word,) in struct.iter_unpack('<I', memoryview(image)[0x2E7D30:0x97B6B8]):
        if first <= word & 0x1FFFFFFF < last:
            raise ValueError(f'retail data contains a pointer into retired range at {first:#x}')


def retail_code_references(code, base):
    """Yield (PC, address, direct jump) for branch targets and register-built pointers."""
    constants = {}
    for index, (word,) in enumerate(struct.iter_unpack('<I', code)):
        pc = base + index * 4
        op, rs, rt, low = word >> 26, (word >> 21) & 31, (word >> 16) & 31, word & 65535
        if op in (2, 3):
            yield pc, (word & 0x3FFFFFF) * 4, True
        if op == 15:
            constants[rt] = low << 16
        elif op in (9, 25, 13) and rs in constants:
            high = constants[rs]
            value = (high | low) if op == 13 else (high + (low if low < 32768 else low - 65536)) & 0xFFFFFFFF
            constants[rt] = value
            yield pc, value, False
        elif op not in (2, 3, 4, 5, 6, 7, 40, 41, 43, 44, 45, 46, 47, 55, 63):
            constants.pop((word >> 11) & 31 if op == 0 else rt, None)
        if op in (2, 3, 4, 5, 6, 7) or (op == 0 and word & 63 in (8, 9)):
            constants.clear()


def allocated_references(image):
    """Yield code references and literal words from file-backed SHF_ALLOC sections."""
    headers, = struct.unpack_from('<I', image, 32)
    stride, count = struct.unpack_from('<HH', image, 46)
    for index in range(count):
        _, kind, flags, base, offset, size, *_ = struct.unpack_from('<10I', image, headers + index * stride)
        if not flags & 2 or kind == 8:
            continue
        data = memoryview(image)[offset:offset + (size & ~3)]
        if flags & 4:
            for pc, value, _ in retail_code_references(data, base):
                yield pc, value, False
        else:
            for at, (word,) in enumerate(struct.iter_unpack('<I', data)):
                yield base + at * 4, word, True
, new, re.M)}
    return replace_once(text, old, new + retired_labels(old, keep, statement))


def bound_stage_cli(description, snapshot, instrument, *, binding_required=True):
    """Run the snapshot/apply interface shared by the retail AOT producers."""
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument('operation', choices=('snapshot', 'apply'))
    parser.add_argument('--input', type=Path, required=True)
    parser.add_argument('--elf', type=Path, required=True)
    parser.add_argument('--binding', type=Path, required=binding_required)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    binding = plain_path(args.binding) if args.binding else None
    if binding and binding.resolve().is_relative_to(plain_path(args.input).resolve()):
        parser.error('binding must be outside input')
    if args.operation == 'apply':
        if args.output is None:
            parser.error('apply requires --output')
        return instrument(args.input, args.output, args.elf, load_binding(binding) if binding else None)
    if binding is None:
        parser.error('snapshot requires --binding')
    record = snapshot(args.input, args.elf)
    with binding.open('x', encoding='utf-8') as stream:
        json.dump(record, stream, indent=2)
        stream.write('\n')
    return None


def load_sibling(owner, module):
    """Load a checked-out producer dependency relative to its caller."""
    path = Path(owner).with_name(module + '.py')
    if not path.is_file() or path.is_symlink():
        raise ValueError(f'missing or symlinked AOT dependency: {path.name}')
    spec = importlib.util.spec_from_file_location(module, path)
    helper = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helper)
    return helper


def retail_word_sites(image, words, offset=0):
    """Find aligned words in the pinned Japanese retail image by guest address."""
    sites = {word: [] for word in words}
    data = memoryview(image)[offset:len(image) & ~3]
    for index, (word,) in enumerate(struct.iter_unpack('<I', data)):
        found = sites.get(word)
        if found is not None:
            found.append(0xFF000 + offset + index * 4)
    return sites


RETAIL_ADDRESS_ALIASES = (0, 0x20000000, 0x30000000, 0x80000000, 0xA0000000)


def verify_retail_callers(image, callers):
    """Check all J/JAL words and literal pointer aliases for retired SDK entries."""
    jumps = {(opcode << 26) | (pc >> 2) for pc in callers for opcode in (2, 3)}
    pointers = {pc | alias for pc in callers for alias in RETAIL_ADDRESS_ALIASES}
    sites = retail_word_sites(image, jumps | pointers)
    for pointer in pointers:
        if sites[pointer]:
            raise ValueError(f'indirect caller of retired entry {pointer:#x} at {sites[pointer][0]:#x}')
    for pc, expected in callers.items():
        direct = sites[0x08000000 | (pc >> 2)] + sites[0x0C000000 | (pc >> 2)]
        if tuple(sorted(direct)) != expected:
            raise ValueError(f'retail caller set changed at {pc:#x}')


def verify_retired_range(image, first, last, allowed):
    """Check J/JAL, nearby address-construction pairs and literal retail data pointers."""
    callers = {pc: [] for pc in allowed}
    high = [deque() for _ in range(32)]
    for offset, (word,) in enumerate(struct.iter_unpack('<I', memoryview(image)[0x1000:0x2E0560])):
        pc = 0x100000 + offset * 4
        op, rs, rt, low = word >> 26, (word >> 21) & 31, (word >> 16) & 31, word & 65535
        target = (word & 0x3FFFFFF) * 4
        if op in (2, 3) and first <= target < last:
            if target not in callers:
                raise ValueError(f'retired entry {target:#x} has an unexpected caller at {pc:#x}')
            callers[target].append(pc)
        if op == 15:
            high[rt].append((pc, low << 16))
        if op in (8, 9, 13, 24, 25):
            while high[rs] and high[rs][0][0] < pc - 1024:
                high[rs].popleft()
            for _, base in high[rs]:
                value = (base | low) if op == 13 else base + (low if low < 32768 else low - 65536)
                if first <= value & 0x1FFFFFFF < last:
                    raise ValueError(f'constructed pointer into retired range at {pc:#x}')
    if any(expected is not None and tuple(callers[pc]) != expected for pc, expected in allowed.items()):
        raise ValueError(f'retail caller set changed for retired range at {first:#x}')
    for (word,) in struct.iter_unpack('<I', memoryview(image)[0x2E7D30:0x97B6B8]):
        if first <= word & 0x1FFFFFFF < last:
            raise ValueError(f'retail data contains a pointer into retired range at {first:#x}')


def retail_code_references(code, base):
    """Yield (PC, address, direct jump) for branch targets and register-built pointers."""
    constants = {}
    for index, (word,) in enumerate(struct.iter_unpack('<I', code)):
        pc = base + index * 4
        op, rs, rt, low = word >> 26, (word >> 21) & 31, (word >> 16) & 31, word & 65535
        if op in (2, 3):
            yield pc, (word & 0x3FFFFFF) * 4, True
        if op == 15:
            constants[rt] = low << 16
        elif op in (9, 25, 13) and rs in constants:
            high = constants[rs]
            value = (high | low) if op == 13 else (high + (low if low < 32768 else low - 65536)) & 0xFFFFFFFF
            constants[rt] = value
            yield pc, value, False
        elif op not in (2, 3, 4, 5, 6, 7, 40, 41, 43, 44, 45, 46, 47, 55, 63):
            constants.pop((word >> 11) & 31 if op == 0 else rt, None)
        if op in (2, 3, 4, 5, 6, 7) or (op == 0 and word & 63 in (8, 9)):
            constants.clear()


def allocated_references(image):
    """Yield code references and literal words from file-backed SHF_ALLOC sections."""
    headers, = struct.unpack_from('<I', image, 32)
    stride, count = struct.unpack_from('<HH', image, 46)
    for index in range(count):
        _, kind, flags, base, offset, size, *_ = struct.unpack_from('<10I', image, headers + index * stride)
        if not flags & 2 or kind == 8:
            continue
        data = memoryview(image)[offset:offset + (size & ~3)]
        if flags & 4:
            for pc, value, _ in retail_code_references(data, base):
                yield pc, value, False
        else:
            for at, (word,) in enumerate(struct.iter_unpack('<I', data)):
                yield base + at * 4, word, True
