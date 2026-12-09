"""Read the flat, authenticated EE translation and publish one complete AOT stage."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import shutil
from types import MappingProxyType


def sha(data):
    return hashlib.sha256(data).hexdigest()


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
