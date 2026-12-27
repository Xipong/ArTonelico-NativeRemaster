"""Versioned game hooks validated against an exact ELF and source instructions.

Hardware constants do not belong here. Profiles describe a recovered game
version; accepting a profile is not evidence of an unrecovered game transition.
"""
from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import re
import struct

UI_PROFILE_PATH = Path(__file__).resolve().parents[1] / 'config/game-bindings/slps-25604-ui.json'


def _keys(value, wanted, label):
    if not isinstance(value, dict) or set(value) != set(wanted):
        raise ValueError(f'{label}: unexpected/missing fields')


def _integer(value, minimum, maximum, label):
    if type(value) is not int or not minimum <= value <= maximum:
        raise ValueError(f'{label}: invalid integer')
    return value


def _hex(value, label):
    if not isinstance(value, str) or not re.fullmatch(r'0x[0-9a-f]{8}', value):
        raise ValueError(f'{label}: expected canonical hexadecimal u32')
    return int(value, 16)


def _unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f'duplicate profile field: {key}')
        result[key] = value
    return result


@dataclass(frozen=True)
class Hook:
    name: str
    group: str
    address: int
    word: int
    aot_first: str


@dataclass(frozen=True)
class SourceProfile:
    name: str
    serial: str
    elf_sha256: str
    address_limit: int
    hooks: tuple[Hook, ...]
    menu_evidence: dict
    profile_sha256: str

    def group(self, group):
        return {h.address: (h.aot_first, h.word) for h in self.hooks if h.group == group}

    def address(self, name):
        for hook in self.hooks:
            if hook.name == name:
                return hook.address
        raise ValueError(f'unknown source symbol: {name}')

    def validate(self, data: bytes):
        if hashlib.sha256(data).hexdigest() != self.elf_sha256:
            raise ValueError(f'unsupported actual ELF for {self.name}')
        image = ElfImage(data, self.address_limit)
        for hook in self.hooks:
            if image.u32(hook.address) != hook.word:
                raise ValueError(f'source instruction drift: {hook.name} at {hook.address:08X}')
        for site in self.menu_evidence['system_menu']['instruction_sites']:
            if image.u32(int(site['address'], 16)) != int(site['word'], 16):
                raise ValueError('System source instruction drift: ' + site['name'])
        return image


def load_profile(path=UI_PROFILE_PATH):
    return parse_profile(Path(path).read_bytes())


def parse_profile(raw: bytes):
    """Validate the same data contract for files and archived source profiles."""
    if not isinstance(raw, bytes) or len(raw) > 128 * 1024:
        raise ValueError('source profile exceeds 128 KiB')
    value = json.loads(raw, object_pairs_hook=_unique_object)
    _keys(value, ('format', 'id', 'serial', 'elf_sha256', 'address_limit', 'evidence', 'hooks', 'menu_evidence'), 'profile')
    if value['format'] != 'at1-game-bindings-v1':
        raise ValueError('unsupported source profile format')
    if not isinstance(value['id'], str) or not re.fullmatch(r'[a-z0-9][a-z0-9-]{0,95}', value['id']):
        raise ValueError('invalid source profile ID')
    if not isinstance(value['serial'], str) or not re.fullmatch(r'[A-Z]{4}_[0-9]{3}\.[0-9]{2}', value['serial']):
        raise ValueError('invalid source serial')
    if not isinstance(value['elf_sha256'], str) or not re.fullmatch(r'[0-9a-f]{64}', value['elf_sha256']):
        raise ValueError('invalid ELF digest')
    if not isinstance(value['evidence'], str) or not value['evidence']:
        raise ValueError('source profile requires evidence')
    limit = _hex(value['address_limit'], 'address limit')
    if not 0 < limit <= 0x02000000:
        raise ValueError('source profile address limit exceeds EE RAM')
    rows = value['hooks']
    if not isinstance(rows, list) or not 0 < len(rows) <= 4096:
        raise ValueError('invalid source hook count')
    hooks, names, addresses = [], set(), set()
    for row in rows:
        _keys(row, ('name', 'group', 'address', 'word', 'aot_first'), 'hook')
        name = row['name']
        if not isinstance(name, str) or not re.fullmatch(r'[a-z][a-z0-9_.]{0,95}', name) or name in names:
            raise ValueError('duplicate/invalid source symbol')
        if row['group'] not in ('ui', 'prompt', 'copy', 'metric'):
            raise ValueError('unknown hook group')
        address, word = _hex(row['address'], name), _hex(row['word'], name)
        if address % 4 or address + 4 > limit or address in addresses:
            raise ValueError('duplicate/unaligned/out-of-bounds source hook')
        first = row['aot_first']
        if not isinstance(first, str) or not first or len(first) > 512 or '\n' in first or '\r' in first:
            raise ValueError('invalid AOT first instruction')
        names.add(name)
        addresses.add(address)
        hooks.append(Hook(name, row['group'], address, word, first))
    menu = value['menu_evidence']
    _keys(menu, ('label_table', 'widget_template', 'system_menu', 'source_spans'), 'menu evidence')
    table = menu['label_table']
    _keys(table, ('address', 'rows', 'stride', 'first_id'), 'label table')
    start = _hex(table['address'], 'label table')
    count = _integer(table['rows'], 1, 256, 'label count')
    _integer(table['stride'], 8, 8, 'label stride')
    _integer(table['first_id'], 0, 0xffff - count, 'first label ID')
    if start % 4 or start + count * table['stride'] > limit:
        raise ValueError('label table bounds')
    widget = menu['widget_template']
    _keys(widget, ('address', 'index', 'stride', 'type_offset', 'expected_type'), 'widget template')
    start = _hex(widget['address'], 'widget template')
    _integer(widget['index'], 0, 255, 'widget index')
    _integer(widget['stride'], 2, 4096, 'widget stride')
    _integer(widget['type_offset'], 0, widget['stride'] - 2, 'widget type offset')
    _integer(widget['expected_type'], 0, 65535, 'widget type')
    if start + widget['index'] * widget['stride'] + widget['type_offset'] + 2 > limit:
        raise ValueError('widget template bounds')
    system = menu['system_menu']
    _keys(system, ('action_id', 'dispatch_table', 'row_dispatch_table', 'highlight_widgets',
                   'instruction_sites', 'native_widget_prepare', 'pc_page'), 'System menu evidence')
    page = system['pc_page']
    _keys(page, ('bodies', 'text_widget_sha256'), 'System PC page')
    if not isinstance(page['bodies'], dict) or not page['bodies']:
        raise ValueError('System PC page requires complete source/AOT body pins')
    digests = [page['text_widget_sha256']]
    for name, proof in page['bodies'].items():
        if not isinstance(name, str) or not re.fullmatch(r'[a-z][a-z0-9_]{0,95}', name):
            raise ValueError('invalid System PC page body name')
        _keys(proof, ('source_sha256', 'aot_sha256'), 'System PC page body')
        digests.extend(proof.values())
    if any(not isinstance(v, str) or not re.fullmatch(r'[0-9a-f]{64}', v) for v in digests):
        raise ValueError('invalid System PC page digest')
    native = system['native_widget_prepare']
    _keys(native, ('source_sha256', 'aot_sha256', 'global_pointer', 'instruction_budget'),
          'System native widget preparation')
    for key in ('source_sha256', 'aot_sha256'):
        if not isinstance(native[key], str) or not re.fullmatch(r'[0-9a-f]{64}', native[key]):
            raise ValueError('invalid System native source digest')
    gp = _hex(native['global_pointer'], 'System global pointer')
    if gp % 4 or gp >= limit:
        raise ValueError('invalid System global pointer')
    _integer(native['instruction_budget'], 1, 4096, 'System native instruction budget')
    _integer(system['action_id'], table['first_id'], table['first_id'] + count - 1, 'System action ID')
    for key in ('dispatch_table', 'row_dispatch_table'):
        address = _hex(system[key], key)
        if address % 4 or address + 4 > limit:
            raise ValueError('System table bounds')
    highlights = system['highlight_widgets']
    _keys(highlights, ('selection', 'arrows'), 'System highlight tables')
    for highlight_address in highlights.values():
        address = _hex(highlight_address, 'System highlight table')
        if address % 4 or address + 4 > limit:
            raise ValueError('System highlight table bounds')
    sites = system['instruction_sites']
    if not isinstance(sites, list) or not 0 < len(sites) <= 64:
        raise ValueError('invalid System source instruction count')
    site_names, site_addresses = set(), set()
    for site in sites:
        _keys(site, ('name', 'address', 'word'), 'System source instruction')
        name = site['name']
        if not isinstance(name, str) or not re.fullmatch(r'[a-z][a-z0-9_]{0,95}', name) or name in site_names:
            raise ValueError('duplicate/invalid System source instruction name')
        address = _hex(site['address'], name)
        _hex(site['word'], name)
        if address % 4 or address + 4 > limit or address in site_addresses:
            raise ValueError('duplicate/unaligned/out-of-bounds System instruction')
        site_names.add(name)
        site_addresses.add(address)
    spans = menu['source_spans']
    if not isinstance(spans, list) or len(spans) > 64:
        raise ValueError('invalid menu source span count')
    span_names = set()
    for span in spans:
        _keys(span, ('name', 'unit', 'begin', 'end'), 'menu source span')
        if not isinstance(span['name'], str) or not re.fullmatch(r'[a-z][a-z0-9_]{0,95}', span['name']) or span['name'] in span_names:
            raise ValueError('duplicate/invalid menu source span name')
        if not isinstance(span['unit'], str) or not re.fullmatch(r'[0-9A-F]{4}', span['unit']):
            raise ValueError('invalid AOT unit')
        begin, end = _hex(span['begin'], 'span begin'), _hex(span['end'], 'span end')
        if begin % 4 or end % 4 or not 0 <= begin < end <= limit:
            raise ValueError('menu source span bounds')
        span_names.add(span['name'])
    return SourceProfile(value['id'], value['serial'], value['elf_sha256'], limit,
                         tuple(hooks), menu, hashlib.sha256(raw).hexdigest())


def inspect_system_menu(image, evidence):
    """Decode only the bound R5900 instruction forms, not an inferred menu API."""
    system = evidence['system_menu']
    sites = {site['name']: site for site in system['instruction_sites']}

    def site(name):
        if name not in sites:
            raise ValueError('missing System instruction binding: ' + name)
        return int(sites[name]['address'], 16), int(sites[name]['word'], 16)

    def immediate(name, opcode, rs, rt, signed=False):
        _, word = site(name)
        if (word >> 26, word >> 21 & 31, word >> 16 & 31) != (opcode, rs, rt):
            raise ValueError('unsupported System instruction form: ' + name)
        value = word & 0xffff
        return value - 0x10000 if signed and value & 0x8000 else value

    def call(name):
        pc, word = site(name)
        if word >> 26 != 3:
            raise ValueError('System call is not JAL: ' + name)
        return ((pc + 4) & 0xf0000000) | ((word & 0x03ffffff) << 2)

    table = evidence['label_table']
    dispatch = image.u32(int(system['dispatch_table'], 16)
                         + (system['action_id'] - table['first_id']) * 4)
    if dispatch != site('dispatch_call')[0] or call('dispatch_call') != site('wrapper_frame')[0]:
        raise ValueError('System action dispatch binding drift')
    spans = {span['name']: span for span in evidence['source_spans']}
    functions = {}
    for name, span_name in (('init_call', 'system_initializer'), ('enter_call', 'system_enter'),
                           ('update_call', 'system_update'), ('draw_call', 'system_draw'),
                           ('leave_call', 'system_leave')):
        target = call(name)
        if span_name not in spans or target != int(spans[span_name]['begin'], 16):
            raise ValueError('System function source span drift: ' + name)
        functions[name.removesuffix('_call')] = f'0x{target:08x}'

    row_count = immediate('selector_rows', 9, 0, 6)
    if not 0 < row_count <= 256 or row_count != immediate('update_bounds', 11, 14, 15) \
            or row_count != immediate('highlight_bounds', 10, 13, 15):
        raise ValueError('System selector/update/highlight row bounds disagree')
    stride = immediate('widget_draw_stride', 9, 16, 16)
    if stride != 48 or stride != immediate('highlight_stride', 9, 0, 9):
        raise ValueError('System widget strides disagree')
    if site('widget_draw_terminator')[1] >> 16 != 0x11e0:
        raise ValueError('System widget traversal lacks the bound null-descriptor exit')
    template = (immediate('template_high', 15, 0, 5) << 16) \
        + immediate('template_low', 9, 5, 5, signed=True)
    widget_count = 0
    for widget_count in range(257):
        if image.u32(template + widget_count * stride) == 0:
            break
        if widget_count == 256:
            raise ValueError('System widget template has no bounded terminator')
        image.read(template + widget_count * stride, stride)
    widget_bytes = image.read(template, (widget_count + 1) * stride)
    update_begin = int(spans['system_update']['begin'], 16)
    update_end = int(spans['system_update']['end'], 16)
    cases = []
    for i in range(row_count):
        target = image.u32(int(system['row_dispatch_table'], 16) + i * 4)
        selection = image.u32(int(system['highlight_widgets']['selection'], 16) + i * 4)
        arrows = image.u32(int(system['highlight_widgets']['arrows'], 16) + i * 4)
        if target % 4 or not update_begin <= target < update_end:
            raise ValueError('System row dispatch leaves the bound update function')
        if not 0 <= selection < widget_count or not 0 <= arrows < widget_count - 1:
            raise ValueError('System highlight index exceeds the widget template')
        cases.append({'row': i, 'update_case': f'0x{target:08x}',
                      'selection_widget': selection, 'arrow_widgets': [arrows, arrows + 1]})
    owner_frame = -immediate('wrapper_frame', 9, 29, 29, signed=True)
    selector_offset = immediate('selector_base', 9, 16, 4)
    index_offset = immediate('selected_index', 33, 16, 14)
    if not 0 < selector_offset < index_offset < owner_frame:
        raise ValueError('System selector does not fit its stack owner')
    cancel_result = immediate('cancel_result', 9, 0, 18)
    pc, branch = site('cancel_branch')
    if branch >> 16 != 0x1052:
        raise ValueError('System cancel branch no longer compares selector result')
    displacement = branch & 0xffff
    if displacement & 0x8000:
        displacement -= 0x10000
    if pc + 4 + displacement * 4 != site('leave_call')[0]:
        raise ValueError('System cancel branch no longer reaches cleanup')
    settings_base = (immediate('settings_base_high', 15, 0, 15) << 16) \
        + immediate('settings_base_low', 9, 15, 13, signed=True)
    return {'action_id': system['action_id'], 'dispatch': f'0x{dispatch:08x}',
            'wrapper': f"0x{site('wrapper_frame')[0]:08x}", 'functions': functions,
            'owner_stack_bytes': owner_frame, 'selector_offset': selector_offset,
            'selected_index_offset': index_offset, 'columns': immediate('selector_columns', 9, 0, 5),
            'rows': row_count, 'selector_initializer': f"0x{call('selector_init'):08x}",
            'selector_update': f"0x{call('selector_update'):08x}",
            'cancel_result': cancel_result, 'settings_base': f'0x{settings_base:08x}',
            'widget_template': {'address': f'0x{template:08x}', 'stride': stride,
                                'records_before_terminator': widget_count,
                                'sha256_including_terminator': hashlib.sha256(widget_bytes).hexdigest(),
                                'origin': [immediate('template_x', 9, 0, 6, signed=True),
                                           immediate('template_y', 9, 0, 7, signed=True)]},
            'row_bindings': cases}

class ElfImage:
    """Read-only bounded ELF32/MIPS mapping. Never infer a file offset from a VA."""

    def __init__(self, data: bytes, address_limit=0x02000000):
        if type(address_limit) is not int or not 0 < address_limit <= 0x02000000:
            raise ValueError('invalid ELF address limit')
        data = bytes(data)
        if not 52 <= len(data) <= 64 * 1024 * 1024 or data[:7] != b'\x7fELF\x01\x01\x01':
            raise ValueError('requires bounded little-endian ELF32')
        if struct.unpack_from('<HHI', data, 16) != (2, 8, 1):
            raise ValueError('requires MIPS executable ELF version 1')
        phoff, = struct.unpack_from('<I', data, 28)
        ehsize, entsize, count = struct.unpack_from('<HHH', data, 40)
        if ehsize != 52 or entsize != 32 or not 0 < count <= 64 or phoff < 52 or phoff + count * entsize > len(data):
            raise ValueError('ELF program header bounds')
        segments, memory_spans = [], []
        for i in range(count):
            kind, offset, address, _, size, memory, _, _ = struct.unpack_from('<8I', data, phoff + i * entsize)
            if kind != 1:
                continue
            if size > memory or offset + size > len(data) or address + memory > address_limit:
                raise ValueError('ELF PT_LOAD bounds')
            # A source byte must have a unique guest identity in both
            # directions. A later load (even just its BSS) cannot shadow
            # any part of an earlier span, including the last NUL.
            if size and any(n and offset < start + n and start < offset + size
                            for start, _, n in segments):
                raise ValueError('overlapping ELF PT_LOAD file spans')
            if memory and any(address < end and start < address + memory
                              for start, end in memory_spans):
                raise ValueError('overlapping ELF PT_LOAD memory spans')
            if memory:
                memory_spans.append((address, address + memory))
            segments.append((offset, address, size))
        if not segments:
            raise ValueError('ELF has no loadable segment')
        self.data, self.segments = data, tuple(segments)
        self._memory_end = max((end for _, end in memory_spans), default=0)

    @property
    def memory_end(self):
        """Exclusive end of validated PT_LOAD memory spans, including BSS."""
        return self._memory_end

    def _map(self, start, size, source):
        if type(start) is not int or type(size) is not int or start < 0 or size <= 0:
            raise ValueError('invalid source span')
        for segment in self.segments:
            delta = start - segment[source]
            if 0 <= delta and delta + size <= segment[2]:
                return segment[1 - source] + delta, segment[2] - delta
        raise ValueError(f'source span is not in exactly one file-backed PT_LOAD: {start:08X}+{size}')

    def offset(self, address, size):
        return self._map(address, size, 1)[0]

    def address(self, offset, size):
        return self._map(offset, size, 0)[0]

    def read(self, address, size):
        offset = self.offset(address, size)
        return self.data[offset:offset + size]

    def u32(self, address):
        return struct.unpack('<I', self.read(address, 4))[0]

    def cstring(self, address, maximum=4096):
        if type(maximum) is not int or not 1 <= maximum <= 4096:
            raise ValueError('invalid C-string bound')
        # Source text must remain in one file-backed mapping up to and including
        # its terminator; BSS, cross-segment strings and aliases are not sources.
        offset, length = self._map(address, 1, 1)
        raw = self.data[offset:offset + min(maximum, length)]
        end = raw.find(b'\0')
        if end < 0:
            raise ValueError('unterminated source C-string')
        return raw[:end + 1]
