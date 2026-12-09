"""Compose authenticated AOT inventories and materialize them at filesystem boundaries."""
import argparse
import ast
from collections import deque
from contextlib import contextmanager
from contextvars import ContextVar
from functools import lru_cache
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


def require_retail_elf(data):
    """Admit the exact immutable retail image used by all native transforms.

    Call targets and source tables are fixed by this whole-image identity.
    Generated C++ remains independently checked by each transform. Normalize
    mutable inputs before caching so later edits cannot reuse an old admission.
    """
    return _retail_elf(bytes(data))


@lru_cache(maxsize=1)
def _retail_elf(data):
    if len(data) != ELF_SIZE or sha(data) != ELF_SHA256:
        raise ValueError('unsupported actual ELF SHA-256/size')
    return data


def retail_image(data):
    from game_source_bindings import ElfImage
    return ElfImage(require_retail_elf(data))


def retail_elf_binding(data, words, *, invalid='unsupported actual ELF SHA-256/size',
                       mapping_error='ELF PT_LOAD mapping drift',
                       opcode_error='hook source instruction drift: {:08X}'):
    try:
        data = require_retail_elf(data)
    except ValueError as exc:
        raise ValueError(invalid) from exc
    phoff = struct.unpack_from('<I', data, 28)[0]
    if phoff > len(data) - 32 or struct.unpack_from('<8I', data, phoff) != ELF_PT_LOAD:
        raise ValueError(mapping_error)
    for pc, word in words.items():
        if struct.unpack_from('<I', data, pc - ELF_VMA_BIAS)[0] != word:
            raise ValueError(opcode_error.format(pc))
    return {'sha256': ELF_SHA256, 'size': len(data),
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


COMPILATION_RECEIPT = 'at1-native-compilation.json'
RAW_RECEIPT = 'at1-raw-ee-translation.json'
NATIVE_STAGES = (
    'text', 'fastboot', 'widescreen', 'fmv', 'movie_file', 'controller', 'card',
    'dialogue_pointer', 'pointer', 'recipe_pointer', 'menu_keyboard', 'battle_pointer',
    'ui_text', 'name_text', 'save_backgrounds', 'resource', 'audio', 'authored_effect',
    'texture_label', 'screen',
)
_current_compilation = ContextVar('at1_native_compilation', default=None)


def original_unit(name, current=None):
    """The admitted translator output, independent of all preceding edits."""
    compilation = _current_compilation.get()
    if compilation is None:
        if current is None:
            raise ValueError('raw source requires a native compilation')
        return current
    return compilation.original[name].decode('ascii')


def original_span(current, first, last, *, owner=None, leading_newline=False):
    if owner is None:
        owner = f'unit_{(first - 0x100000) // 0x4000:04X}.cpp'
    return source_block(original_unit(owner, current), first, last,
                        leading_newline=leading_newline)


def previous_stage(mode):
    compilation = _current_compilation.get()
    if compilation is None or mode not in compilation.stages:
        raise ValueError('missing native compilation predecessor: ' + mode)
    return compilation.stages[mode]


def source_inventory(project):
    """One dependency owner for code generation and its native consumers."""
    project = plain_path(project).resolve()
    files = {}
    pending = list((project / 'tools').glob('instrument*.py')) + [
        project / 'tools' / name for name in ('aot_stage.py', 'compile_native_ui_text.py', 'build_native_resources.py',
                                            'at1_lzr.py', 'at1_iso_root.py')]
    while pending:
        path = pending.pop()
        name = path.relative_to(project).as_posix()
        if name in files:
            continue
        data = plain_path(path).read_bytes()
        files[name] = sha(data)
        dependencies = set()
        for node in ast.walk(ast.parse(data)):
            if isinstance(node, ast.Import):
                dependencies.update(alias.name.split('.')[0] for alias in node.names)
            elif isinstance(node, ast.ImportFrom) and node.module:
                dependencies.add(node.module.split('.')[0])
            elif isinstance(node, ast.Call) and getattr(node.func, 'id', '') == 'load_sibling':
                if len(node.args) > 1 and isinstance(node.args[1], ast.Constant):
                    dependencies.add(node.args[1].value)
        pending.extend(candidate for module in dependencies
                       if (candidate := project / 'tools' / (module + '.py')).is_file())
    for pattern in ('config/**/*.json', 'native/**/*',
                    'upstream/runtime/runtime/include/**/*', 'upstream/runtime/runtime/src/**/*',
                    'upstream/runtime/engine/**/*'):
        for path in project.glob(pattern):
            if path.suffix not in ('.json', '.hpp', '.h', '.cpp', '.inc', '.rs', '.toml') or not path.is_file():
                continue
            plain_path(path)
            files[path.relative_to(project).as_posix()] = sha(path.read_bytes())
    return dict(sorted(files.items()))


def validate_compilation_record(record, *, elf_sha=None, source_hashes=None, complete=True):
    """Validate the same portable receipt in a build tree and a SOURCE archive."""
    if not isinstance(record, dict) or set(record) != {
            'format', 'raw', 'input', 'output', 'sources', 'stages'} or record['format'] != 'at1-native-compilation-v1':
        raise ValueError('native compilation format/fields drift')
    for field in ('input', 'output', 'sources'):
        values = record[field]
        if not isinstance(values, dict) or not values:
            raise ValueError('native compilation missing ' + field)
        for name, value in values.items():
            if (not isinstance(name, str) or not name or Path(name).is_absolute()
                    or '..' in Path(name).parts or '\\' in name
                    or (field != 'sources' and '/' in name)
                    or not isinstance(value, str) or not re.fullmatch(r'[0-9a-f]{64}', value)):
                raise ValueError('native compilation invalid ' + field + ' member')
        if COMPILATION_RECEIPT in values or RAW_RECEIPT in values:
            raise ValueError('native compilation recursive inventory')
    stages = record['stages']
    if not isinstance(stages, dict) or not stages or list(stages) != list(NATIVE_STAGES[:len(stages)]):
        raise ValueError('native compilation stage order/inventory drift')
    if complete and len(stages) != len(NATIVE_STAGES):
        raise ValueError('incomplete native compilation')
    if any(not isinstance(value, dict) for value in stages.values()):
        raise ValueError('native compilation stage metadata drift')
    raw = record['raw']
    if (not isinstance(raw, dict) or raw.get('format') != 'at1-raw-ee-translation-v1'
            or raw.get('files') != record['input'] or not isinstance(raw.get('inputs'), dict)
            or raw['inputs'].get('elf') != (elf_sha or ELF_SHA256)):
        raise ValueError('native compilation raw producer/inventory drift')
    for mode, metadata in stages.items():
        producer = 'tools/instrument_' + mode + '_units.py'
        if producer not in record['sources'] or ('instrumenter_sha256' in metadata and
                metadata['instrumenter_sha256'] != record['sources'][producer]):
            raise ValueError('native compilation instrumenter provenance drift: ' + mode)
        for field in ('module_sources', 'adapter_sources', 'module'):
            for name, value in metadata.get(field, {}).items():
                path = 'native/' + name if field == 'module' else name
                if record['sources'].get(path) != value:
                    raise ValueError('native compilation consumer provenance drift: ' + path)
    if source_hashes is not None:
        expected = {name: value.get('sha256') if isinstance(value, dict) else value
                    for name, value in source_hashes.items()}
        if any(expected.get(name) != value for name, value in record['sources'].items()):
            raise ValueError('native compilation source provenance drift')
    return record


def write_raw_translation_receipt(output, inputs):
    """Record the stable translator invocation at its actual production boundary."""
    output = plain_path(output)
    files = read_inputs(output)
    if RAW_RECEIPT in files:
        raise ValueError('raw translation already admitted')
    record = {'format': 'at1-raw-ee-translation-v1', 'inputs': dict(inputs),
              'files': file_hashes(files)}
    with (output / RAW_RECEIPT).open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(record, indent=2) + '\n')
    return record


class Compilation:
    """One original source view, one evolving result, and one publication."""

    def __init__(self, original, raw, sources):
        self.original = MappingProxyType(dict(original))
        self.files = self.original
        self.raw = raw
        self.sources = sources
        self.stages = {}

    @contextmanager
    def editing(self):
        token = _current_compilation.set(self)
        try:
            yield self
        finally:
            _current_compilation.reset(token)

    @property
    def record(self):
        return {'format': 'at1-native-compilation-v1', 'raw': self.raw,
                'input': file_hashes(self.original), 'output': file_hashes(self.files),
                'sources': self.sources, 'stages': self.stages}

    def write(self, output):
        record = validate_compilation_record(self.record, complete=False)
        publish(plain_path(output), {**self.files, COMPILATION_RECEIPT:
            (json.dumps(record, indent=2) + '\n').encode()})
        return record


def file_hashes(files):
    return {name: sha(data) for name, data in files.items()}


class AotStage:
    """One immutable source inventory and its complete successor.

    Transform algorithms never own directories. CLI, build and cache consumers
    share this operation; only the outer caller materializes the final tree.
    """

    def __init__(self, inputs, receipt, *, require_header=True):
        self.inputs = MappingProxyType(dict(inputs))
        self.receipt = receipt
        if require_header and ('units.hpp' not in inputs or not any(
                re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', name) for name in inputs)):
            raise ValueError('missing generated units.hpp/unit sources')
        if receipt in inputs:
            raise ValueError(f'AOT stage already applied: {receipt}')

    def output_hashes(self, files, input_hashes):
        # Unchanged immutable bytes retain their independently checked digest.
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
        if self.receipt in files:
            raise ValueError(f'AOT receipt collides with an input: {self.receipt}')
        if _current_compilation.get() is not None:
            return MappingProxyType(dict(files)), record
        receipt = (json.dumps(record, indent=2) + '\n').encode('utf-8')
        return MappingProxyType({**files, self.receipt: receipt}), record


class AotProducer:
    """A transform plus its filesystem entry point and receipt-owned sidecar.

    compose() is the sole execution path. Calling the producer as the existing
    instrument(folder, output, elf, ...) API only admits and publishes files.
    """

    def __init__(self, receipt, transform, *, sidecar=None, require_header=True):
        self.receipt = receipt
        self.transform = transform
        self.sidecar = sidecar
        self.require_header = require_header

    def compose(self, files, elf, *args, **options):
        stage = AotStage(files, self.receipt, require_header=self.require_header)
        return self.transform(stage, elf, *args, **options)

    def sidecar_bytes(self, record):
        if self.sidecar is None:
            return None
        binding = record if self.sidecar == 'receipt' else record[self.sidecar]
        return (json.dumps(binding, indent=2) + '\n').encode('utf-8')

    def __call__(self, folder, output, elf, *args, **options):
        folder, output = plain_path(folder).resolve(), plain_path(output).resolve()
        if output.exists():
            raise ValueError('existing output refused: fresh disjoint output required')
        if folder.is_relative_to(output) or output.is_relative_to(folder):
            raise ValueError('input/output overlap: fresh disjoint output required')
        before = read_inputs(folder, require_header=self.require_header)
        files, record = self.compose(before, elf, *args, **options)
        if before != read_inputs(folder, require_header=False):
            raise ValueError('generated input changed during translation')
        publish(output, files)
        return record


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


def publish(output, files):
    """Claim a fresh directory, write its members, and roll back a partial stage."""
    output.mkdir(parents=True)
    try:
        for name, data in files.items():
            with (output / name).open('xb') as stream:
                stream.write(data)
    except BaseException:
        shutil.rmtree(output)
        raise


def retire_dispatch_entries(source, unit, retired, *, check_unit_calls=False):
    """Remove local jumps and entry slots made unreachable by a native replacement."""
    removed = set()

    def remove_case(match):
        if match[2] not in retired:
            return match[0]
        removed.add(match[1])
        return ''

    source = re.sub(r'^    case (\d+)u: goto L_([0-9A-F]{8});\n', remove_case, source, flags=re.M)
    if retired.intersection(re.findall(r'goto L_([0-9A-F]{8});', source)):
        raise ValueError(f'live branch to a retired continuation in unit {unit}')
    if check_unit_calls and removed.intersection(re.findall(rf'\bunit_{unit}\(c, (\d+)u,', source)):
        raise ValueError(f'live dispatch to a retired continuation in unit {unit}')
    table = re.search(rf'const std::uint16_t entries_{unit}\[4096\] = \{{(.*?)\n\}};', source, re.S)
    values = re.findall(r'\b\d+\b', table[1]) if table else []
    if len(values) != 4096 or not removed.issubset(values):
        raise ValueError(f'continuation table drift in unit {unit}')
    cleared = re.sub(r'\b\d+\b', lambda match: '0' if match[0] in removed else match[0], table[1])
    return source[:table.start(1)] + cleared + source[table.end(1):]


def source_block(text, first, last, *, leading_newline=False):
    """Select a complete half-open interval of labels, or the tail of a unit."""
    def position(pc):
        label = ('\n' if leading_newline else '') + f'L_{pc:08X}:\n'
        begin = text.find(label)
        if begin < 0 or text.find(label, begin + 1) >= 0:
            raise ValueError(f'missing or duplicate AOT label {pc:08X}')
        return begin

    begin = position(first)
    end = position(last) if last else text.rindex('\n}\n\n}')
    if end <= begin:
        raise ValueError(f'reversed AOT source span at {first:08X}')
    return text[begin:end]


def source_block_with_newline(text, first, last):
    return source_block(text, first, last, leading_newline=True)


def source_sites(sources, tokens):
    """Index all occurrences of exact labels or hook expressions in one pass."""
    sites = {token: [] for token in tokens}
    if sites:
        separator = b'|' if isinstance(next(iter(sites)), bytes) else '|'
        pattern = re.compile(separator.join(map(re.escape, sites)))
        for name, text in sources.items():
            for hit in pattern.finditer(text):
                sites[hit[0]].append((name, hit.start(), hit.end()))
    return sites


def skip_probe(text, offset, pc):
    probe = f'    probe(c, 0x{pc:08X}u);\n'
    return offset + len(probe) if text.startswith(probe, offset) else offset


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f'expected one source expression: {old[:100]!r}')
    return text.replace(old, new, 1)


def retired_labels(text, keep, statement, *, leading_newline=False, always=False):
    """Emit the existing source continuation labels in their original order."""
    prefix = '\n' if leading_newline else ''
    labels = ''.join(f'{prefix}L_{pc}:\n' for pc in
                     re.findall(r'^L_([0-9A-F]{8}):$', text, re.M)
                     if int(pc, 16) not in keep)
    return labels + (f'    {statement}\n' if labels or always else '')


def replace_retired_span(text, first, last, new, statement):
    old = source_block(text, first, last)
    keep = {int(pc, 16) for pc in re.findall(r'^L_([0-9A-F]{8}):$', new, re.M)}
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
