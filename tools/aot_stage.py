"""Compose authenticated AOT inventories and materialize them at filesystem boundaries."""
import ast
from collections import deque
from collections.abc import Mapping
from functools import lru_cache
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import struct
from types import MappingProxyType


def sha(data):
    return hashlib.sha256(data).hexdigest()


ELF_SHA256 = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
ELF_SIZE = 9974324
ELF_VMA_BIAS = 0xff000
ELF_PT_LOAD = (1, 0x1000, 0x100000, 0x100000, 9938616, 12745834, 7, 4096)


def retail_instruction(image, pc):
    """Read one EE instruction from the fixed, file-backed retail mapping.

    Callers still authenticate the whole image through require_retail_elf or
    retail_elf_binding; this helper does not replace source admission.
    """
    _, _, first, _, size, *_ = ELF_PT_LOAD
    if type(pc) is not int or pc % 4 or not first <= pc <= first + size - 4:
        raise ValueError(f'EE instruction outside retail code mapping: {pc!r}')
    offset = pc - ELF_VMA_BIAS
    if offset + 4 > len(image):
        raise ValueError(f'truncated EE instruction at {pc:08X}')
    return struct.unpack_from('<I', image, offset)[0]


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
        if retail_instruction(data, pc) != word:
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


def generated_members(folder, *, require_header=True):
    members = input_members(folder)
    names = {path.name for path in members}
    if require_header and ('units.hpp' not in names or
                           not any(re.fullmatch(r'unit_[0-9A-F]{4}\.cpp', n) for n in names)):
        raise ValueError('missing generated units.hpp/unit sources')
    return members


def read_inputs(folder, *, require_header=True):
    return {path.name: path.read_bytes() for path in generated_members(folder, require_header=require_header)}


def generated_hashes(folder):
    """Apply the same input checks and SHA-256 to every file, one unit at a time."""
    return {path.name: sha(path.read_bytes()) for path in generated_members(folder)}


def matches_inputs(folder, expected):
    """Check exact membership and bytes without retaining another generated tree."""
    members = generated_members(folder)
    return len(members) == len(expected) and all(
        path.name in expected and path.read_bytes() == expected[path.name] for path in members)


COMPILATION_RECEIPT = 'at1-native-compilation.json'
RAW_RECEIPT = 'at1-raw-ee-translation.json'
NATIVE_STAGES = (
    'fastboot', 'text', 'widescreen', 'fmv', 'movie_file', 'controller', 'card',
    'dialogue_pointer', 'pointer', 'recipe_pointer', 'menu_keyboard', 'battle_pointer',
    'ui_text', 'name_text', 'save_backgrounds', 'resource', 'audio', 'authored_effect',
    'texture_label', 'screen',
)


@lru_cache(maxsize=96)
def _imports(data):
    """Parse identical tool bytes once. Resolve paths and reread files on every pass."""
    modules = set()
    pending = [ast.parse(data)]
    while pending:
        node = pending.pop()
        if isinstance(node, ast.Import):
            modules.update(alias.name.split('.')[0] for alias in node.names)
        elif isinstance(node, ast.ImportFrom) and node.module:
            modules.add(node.module.split('.')[0])
        elif not isinstance(node, ast.expr):
            # Import statements can be nested in any suite (including match
            # cases and exception handlers), never inside an expression.
            pending.extend(ast.iter_child_nodes(node))
    return frozenset(modules)


AOT_TOOL_ROOTS = (
    'tools/aot_stage.py', 'tools/native_compilation.py', 'tools/compile_native_ui_text.py',
    'tools/build_native_resources.py', 'tools/at1_lzr.py', 'tools/at1_iso_root.py',
    # Loaded by file path from the pinned engine, not a local Python import.
    'upstream/runtime/core/tools/tkte_banks.py',
    'upstream/runtime/core/tools/tkte_dispatch.py', 'upstream/runtime/core/tools/tkte_media.py',
)


def _tool_inventory(project, pending):
    files = {}
    while pending:
        path = pending.pop()
        name = path.relative_to(project).as_posix()
        if name in files:
            continue
        data = plain_path(path).read_bytes()
        files[name] = sha(data)
        pending.extend(candidate for module in _imports(data)
                       if (candidate := project / 'tools' / (module + '.py')).is_file())
    return files


def aot_tool_inventory(project, *, extra=(), include_instrumenters=True):
    """Bind the production Python graph and its non-imported configuration."""
    project = plain_path(project).resolve()
    pending = list((project / 'tools').glob('instrument*.py')) if include_instrumenters else []
    pending.extend(project / name for name in (*AOT_TOOL_ROOTS, *extra))
    # An edited package selects a different producer without importing it.
    from resource_profile import PACKAGE_FILE, EDIT_INPUTS, selected_package
    if (project / PACKAGE_FILE).exists() and selected_package(project)['format'] == 'at1-native-resources-edited-v1':
        pending.extend(project / name for name in EDIT_INPUTS)
    files = _tool_inventory(project, pending)
    for path in project.glob('config/**/*.json'):
        if path.is_file():
            files[path.relative_to(project).as_posix()] = sha(plain_path(path).read_bytes())
    return files


def instrumenter_tool_inventory(project, mode):
    """The remaining textual transform and its local helper modules."""
    return _tool_inventory(project, [project / 'tools' / f'instrument_{mode}_units.py'])


def source_inventory(project):
    """One dependency owner for code generation and its native consumers."""
    project = plain_path(project).resolve()
    files = aot_tool_inventory(project)
    for root in ('native', 'upstream/runtime/runtime/include', 'upstream/runtime/runtime/src',
                 'upstream/runtime/engine', 'upstream/runtime/core/recomp',
                 'upstream/runtime/core/runtime', 'upstream/runtime/core/engine'):
        # Check the directory chain once for its siblings on each traversal.
        # Every file still needs a fresh type check and content hash.
        for directory, _, names in os.walk(project / root):
            folder = plain_path(directory)
            prefix = folder.relative_to(project).as_posix() + '/'
            for name in names:
                path = folder / name
                if path.suffix not in ('.json', '.hpp', '.h', '.cpp', '.inc', '.inl', '.rs', '.toml'):
                    continue
                mode = path.lstat().st_mode
                if stat.S_ISLNK(mode):
                    raise ValueError('symlink path refused: ' + str(path))
                if stat.S_ISREG(mode):
                    files[prefix + name] = sha(path.read_bytes())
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
            or raw['inputs'].get('elf') != (elf_sha or ELF_SHA256)
            or not isinstance(raw['inputs'].get('translator'), str)
            or not re.fullmatch(r'[0-9a-f]{64}', raw['inputs']['translator'])):
        raise ValueError('native compilation raw producer/inventory drift')
    from native_plan import GENERATED_STAGES
    for mode, metadata in stages.items():
        producer = ('tools/native_plan.py' if mode in GENERATED_STAGES else
                    'tools/instrument_' + mode + '_units.py')
        if producer not in record['sources'] or ('instrumenter_sha256' in metadata and
                metadata['instrumenter_sha256'] != record['sources'][producer]):
            raise ValueError('native compilation instrumenter provenance drift: ' + mode)
        generated = metadata if mode in GENERATED_STAGES else metadata.get('native_plan')
        if (not isinstance(generated, dict) or generated.get('format') != 'at1-native-plan-v1' or
                generated.get('translator_sha256') != raw['inputs']['translator'] or
                generated.get('instrumenter_sha256') != record['sources'].get('tools/native_plan.py')):
            raise ValueError('native compilation generator provenance drift: ' + mode)
        assets = metadata.get('assets', {})
        if not isinstance(assets, dict) or any(name not in record['output'] or record['output'][name] != value
                                               for name, value in assets.items()):
            raise ValueError('native compilation asset provenance drift: ' + mode)
        for field in ('module_sources', 'adapter_sources', 'module'):
            values = metadata.get(field, {})
            if not isinstance(values, dict):
                raise ValueError('native compilation invalid consumer metadata: ' + field)
            for name, value in values.items():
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
    files = generated_hashes(output)
    if RAW_RECEIPT in files:
        raise ValueError('raw translation already admitted')
    record = {'format': 'at1-raw-ee-translation-v1', 'inputs': dict(inputs),
              'files': files}
    with (output / RAW_RECEIPT).open('x', encoding='utf-8') as stream:
        stream.write(json.dumps(record, indent=2) + '\n')
    return record


class FileInventory(Mapping):
    """Own immutable input bytes and their SHA-256s within one compilation.

    Disk reads always start a new inventory. A transform can carry a digest
    forward only for the exact same bytes object under the same name. Neither
    receipts nor cached metadata supply digests to this view.
    """

    def __init__(self, files, *, previous=None):
        self._files = MappingProxyType({name: body if type(body) is bytes else memoryview(body).tobytes()
                                        for name, body in files.items()})
        prior = previous._hashes if isinstance(previous, FileInventory) else {}
        self._hashes = {name: prior[name] for name, body in self._files.items()
                        if name in prior and body is previous[name]}

    def __getitem__(self, name):
        return self._files[name]

    def __or__(self, changes):
        return {**self._files, **changes}

    def __iter__(self):
        return iter(self._files)

    def __len__(self):
        return len(self._files)

    def hashes(self):
        # Uncached compilers need only the raw and final sets, not every
        # intermediate stage. A caller editing its receipt must not alter us.
        if len(self._hashes) != len(self):
            self._hashes = {name: self._hashes[name] if name in self._hashes else sha(body)
                            for name, body in self._files.items()}
        return self._hashes.copy()


def frozen_files(files, *, previous=None):
    return files if isinstance(files, FileInventory) else FileInventory(files, previous=previous)


def fresh_compilation_output(output, origin=None):
    """Check publication ownership before work and again at the actual write."""
    output = plain_path(output).resolve()
    if origin is not None:
        origin = plain_path(origin).resolve()
        if output.is_relative_to(origin) or origin.is_relative_to(output):
            raise ValueError('input/output overlap: fresh disjoint output required')
    if output.exists():
        raise ValueError('existing output refused: fresh disjoint output required')
    return output


class Compilation:
    """One original source view, one evolving result, and one publication."""

    def __init__(self, original, raw, sources, *, origin=None):
        self.original = frozen_files(original)
        self.files = self.original
        self.origin = origin
        self.raw = raw
        self.sources = sources
        self.stages = {}

    @property
    def record(self):
        return {'format': 'at1-native-compilation-v1', 'raw': self.raw,
                'input': file_hashes(self.original), 'output': file_hashes(self.files),
                'sources': self.sources, 'stages': self.stages}

    def write(self, output):
        output = fresh_compilation_output(output, self.origin)
        record = validate_compilation_record(self.record, complete=False)
        publish(output, {**self.files, COMPILATION_RECEIPT:
            (json.dumps(record, indent=2) + '\n').encode()})
        return record


def file_hashes(files):
    if isinstance(files, FileInventory):
        return files.hashes()
    return {name: sha(data) for name, data in files.items()}


def parse_binding(data):
    if len(data) > 4 << 20:
        raise ValueError('binding size bound')

    def unique(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError('duplicate binding key: ' + key)
            result[key] = value
        return result

    return json.loads(data.decode('utf-8'), object_pairs_hook=unique,
                      parse_constant=lambda v: (_ for _ in ()).throw(ValueError('invalid JSON constant: ' + v)))


def load_binding(path):
    path = plain_path(path)
    if path.stat().st_size > 4 << 20:
        raise ValueError('binding size bound')
    return parse_binding(path.read_bytes())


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
