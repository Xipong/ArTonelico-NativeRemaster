"""Compile retail UI operands and attach native consumers at decoded instructions."""
from pathlib import Path
import struct

from aot_stage import retail_elf_binding, sha
from compile_native_text_overlay import BINDING, exact_keys
from game_source_bindings import UI_PROFILE_PATH, inspect_system_menu, load_profile
from native_sources import DESKTOP_SOURCES, TEXTURE_LABEL_NATIVE_SOURCES, UI_INSTRUMENTATION_SOURCES

PROFILE = load_profile()

PAGE_BODY_NAMES = frozenset((
    'system_initializer', 'system_update', 'system_draw', 'system_wrapper',
    'selector_initializer', 'selector_reset', 'selector_dimensions', 'selector_cells',
    'selector_update', 'selector_runtime', 'widget_runtime', 'widget_attach', 'text_widget_constructor', 'text_widget_case',
    'widget_list_draw', 'widget_pixel_wrapper', 'glyph_packet',
))

DIALOGUE_DECLARATIONS = '''namespace ps2::at1_ui_text {
bool begin_dialogue(Cpu &, std::span<const MenuCodepoint>);
bool dialogue_glyph(Cpu &);
int finish_dialogue(Cpu &, std::span<const MenuCodepoint>);
}
'''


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
        if name == 'choice_sources':
            continue  # Only the label compiler needs the authored text pointers.
        if name == 'layout':
            lines.append('    .layout = {')
            for field, item in value.items():
                if field in ('selection', 'arrows'):
                    continue
                if field == 'meters':
                    rendered = '{{' + ', '.join('{' + ', '.join(map(number, row)) + '}' for row in item) + '}}'
                else:
                    rendered = array(item) if isinstance(item, list) else number(item)
                lines.append(f'        .{field} = {rendered},')
            lines.append('    },')
        else:
            lines.append(f'    .{name} = {array(value) if isinstance(value, list) else number(value)},')
    return '\n'.join(lines + ['};', '}', ''])


def menu_draw_prefix(profile, image, system):
    # JALs authenticating the live saved-return chain in the native owner.
    for address, target in ((0x117638, 0x13233c), (0x1163ec, 0x116588), (0x119074, 0x1163b0),
                            (0x2bedec, 0x119060), (0x11e4e0, 0x119060), (0x11e428, 0x11e444),
                            (0x2cda88, 0x11e3d4), (0x2c0700, 0x185120), (0x2c09b0, 0x1163b0),
                            (0x2c18ec, 0x2c0624), (0x2c22cc, 0x2c189c), (0x327d2c, 0x2c22a4),
                            (0x2bf68c, 0x2c189c)):
        if image.u32(address) != (0x0c000000 | (target >> 2)):
            raise ValueError('native menu label caller drift')
    card = 0x418230
    name = card + 2 * 48
    if (image.u32(0xa2cdc8) != 0x2c06f4 or image.u32(0x96814c) != 0x117164 or
            [image.u32(card + o) for o in (0,12,16,20)] != [0x411020,14,192,94] or
            [image.u32(name + o) for o in (4,12,16,20,24)] != [0x90011,15,0,0,0x94d2b8]):
        raise ValueError('native Items target card/name template drift')
    # Inventory's mode-3 type-15 name is built from the item resolver
    # and rendered through the *ranged* list, not the vtable-adjacent list.
    for address, target in ((0x2c4974, 0x31adf4), (0x31adfc, 0x142730),
                            (0x142784, 0x142338), (0x142650, 0x116420),
                            (0x1426b0, 0x116420), (0x116478, 0x116588),
                            (0x142400, 0x11e274), (0x31b0c8, 0x2d81e4), (0x31b720, 0x2d81e4),
                            (0x2c4b3c, 0x31bf00), (0x31b92c, 0x31ad94),
                            (0x31bf30, 0x142ca8), (0x142cf0, 0x142d70)):
        if image.u32(address) != (0x0c000000 | (target >> 2)):
            raise ValueError('native inventory name caller/producer drift')
    if image.u32(0x11e184) != 0xadee0018 or image.u32(0x31b0d0) != 0xae220004:
        raise ValueError('native inventory name pointer store drift')
    if (struct.unpack('<5I', image.read(0x31ad94, 20)) != (0x848f0004, 0x278eb0c0, 0x01ee7821, 0x03e00008, 0x91e20000) or
            image.read(0xa79b30, 8) != bytes((2, 2, 5, 5, 4, 0, 0, 0)) or
            struct.unpack('<6I', image.read(0x58f058 + 3*24, 24)) != (0x4207b0, 10, 4, 4, 6, 46) or
            struct.unpack('<4I', image.read(0x31bf20, 16)) != (0x26240010, 0x86250004, 0x86270006, 0x26280900) or
            struct.unpack('<7I', image.read(0x142dbc, 28)) != (0xae110000, 0xae12000c, 0xae130010, 0xae140014,
                                                               0xae150018, 0xae16001c, 0xae170024) or
            image.u32(0x31b080) != 0xa6134fc0 or image.u32(0x31b098) != 0x26310900):
        raise ValueError('native inventory mode-3 factory/command arena drift')
    # Slot 1/type 2 writes the packed tint, not the decimal amount.
    if (struct.unpack('<5I', image.read(0x31b7c4, 20)) != (0xa68f0020, 0xa6910022, 0x3c0f433d, 0x35efde80, 0xae8f0024) or
            image.u32(0x968160) != 0x117648):
        raise ValueError('native inventory quantity command/consumer drift')
    for index in range(10):
        name = 0x4208d0 + index * 4 * 48
        quantity = name + 48
        digit = 0x40ce90 + index * 20
        uv0, uv1 = struct.unpack('<h2xh', image.read(digit + 2, 6))
        if ([image.u32(name + o) for o in (0,4,12,16,20)] != [0xc265b0, (19+24*index)*65536+63, 15, 0, 0] or
                [image.u32(quantity + o) for o in (0,4,12)] != [0x40ce90, (20+24*index)*65536+250, 20] or
                uv1 - uv0 + 1 != 12):
            raise ValueError('native inventory name/quantity geometry drift')
    table = profile.menu_evidence['label_table']
    rows = [struct.unpack('<II', image.read(int(table['address'], 16) + i * 8, 8))
            for i in range(table['rows'])]
    if [i for _, i in rows] != list(range(4,18)):
        raise ValueError('native field menu ID order drift')
    stock = system['widgets']
    for offset in system['layout']['choices']:
        if int.from_bytes(image.read(stock + offset - 12, 2), 'little') != 16:
            raise ValueError('native System value widget is not type 16')
    # The retail list authenticates character identities, not pixels/metrics.
    # Keep CP932 decoding exact and deterministic even on non-Windows builders.
    codepoints = {}
    for pair in sorted(set(struct.unpack('>2279H', image.read(0x644ef0, 4558)))):
        try:
            text = pair.to_bytes(2, 'big').decode('cp932')
        except UnicodeDecodeError:
            continue
        if len(text) == 1 and pair >= 0x8000:
            scalar = ord(text)
            if 0x20 <= scalar < 0xd800 or 0xf900 <= scalar <= 0xffff:
                codepoints[pair] = scalar

    def row(source):
        raw = image.read(source,17).split(b'\0',1)
        if len(raw)!=2 or not raw[0] or len(raw[0])%2:
            raise ValueError('native menu original is not a bounded plain C-string')
        pairs = struct.unpack(f'>{len(raw[0])//2}H',raw[0])
        if not all(p in codepoints for p in pairs):
            raise ValueError('native menu source pair missing from bound CP932 character map')
        return f'    {{{source}u, {{{", ".join(f"{p}u" for p in pairs)}}}}},\n'

    main = ''.join(row(source) for source, _ in rows)
    values = ''.join(row(source) for source in sorted({s for choice in system['choice_sources'] for s in choice}))
    names = ''.join(row(image.u32(0x6f2028 + slot * 4)) for slot in range(8))
    encoded = [f'{{0x{pair:04x}u,0x{scalar:04x}u}},' for pair, scalar in codepoints.items()]
    codec = '\n'.join('    ' + ' '.join(encoded[i:i+8]) for i in range(0, len(encoded), 8))
    return (DIALOGUE_DECLARATIONS + 'namespace {\nconstexpr ps2::at1_ui_text::MenuLabel at1_main_labels[]{\n' + main +
            '};\nconstexpr ps2::at1_ui_text::MenuLabel at1_system_labels[]{\n' + values +
            '};\nconstexpr ps2::at1_ui_text::MenuLabel at1_item_names[]{\n' + names +
            '};\nconstexpr ps2::at1_ui_text::MenuCodepoint at1_label_pairs[]{\n' + codec + '\n};\n'
            '[[maybe_unused]] const bool at1_system_labels_registered = [] {\n'
            '    ps2::at1_ui_text::system_labels = {at1_system_labels, at1_label_pairs};\n'
            '    return true;\n}();\n}\n')


def system_root_skin(image, widgets):
    """Compile the original ordered list into immutable paint operands.

    The preparation body's decoded stores own visibility, values and variants.
    Widget records are read here only; the native page holds no mutable copy.
    """
    layout = widgets['layout']
    stride = layout['stride']
    records = [image.read(widgets['widgets'] + i * stride, stride)
               for i in range(widgets['widget_bytes'] // stride)]
    kinds = {0: 'sprite', 3: 'mirror', 5: 'stretch', 11: 'panel',
             16: 'value', 20: 'number', 25: 'bezel'}
    if len(records) != 47:
        raise ValueError('System root ordered widget count drift')

    def field(offset, member, kind):
        index, actual = divmod(offset, stride)
        if (actual != member or not 0 <= index < len(records) or
                struct.unpack_from('<H', records[index], 12)[0] != kind):
            raise ValueError('System root prepared field/kind drift')
        return index

    # The numeric case selects font 2 through these exact address-forming
    # instructions. Its alphabet, including the minus sign, owns sprite order.
    high, low = image.u32(0x1176f8), image.u32(0x1176fc)
    if high >> 16 != 0x3c0f or low >> 16 != 0x25ee:
        raise ValueError('System numeric font address form drift')
    font = ((high & 0xffff) << 16) + struct.unpack('<h', struct.pack('<H', low & 0xffff))[0]
    alphabet = image.cstring(image.u32(font + 20), 32)[:-1]
    if alphabet != b'0123456789+-*/:. ':
        raise ValueError('System numeric font alphabet drift')

    sprites, elements, tables = [], [], {}
    for index, record in enumerate(records):
        source, = struct.unpack_from('<I', record)
        x, y, variant, spacing, kind, flags = struct.unpack_from('<6h', record, 4)
        width, height = struct.unpack_from('<2i', record, 16)
        if kind not in kinds or variant or spacing or flags or any(record[28:]):
            raise ValueError('System root widget fields drift')
        variants = any(offset == index * stride + 8 for offset in layout['modes'])
        count = (0 if kind == 16 else len(alphabet) if kind == 20 else
                 9 if kind == 11 else 3 if kind == 25 or variants else 1)
        first = 0
        if count:
            key = (source, count)
            if key not in tables:
                tables[key] = len(sprites)
                sprites.extend(list(struct.unpack('<10h', image.read(source + 20*j, 20)))
                               for j in range(count))
            first = tables[key]
            if any(sprite[5] <= 0 or sprite[6] <= 0 for sprite in sprites[first:first+count]):
                raise ValueError('System root sprite extent drift')
        elements.append({'kind': kinds[kind], 'rect': [x, y, width, height], 'hit': [0, 0, 0, 0],
                         'source': source, 'first_sprite': first, 'sprite_count': count,
                         'selected_row': -1, 'variant_setting': -1, 'value_setting': -1,
                         'target': -1, 'value': 'fixed'})

    # These are the six authored caption records, already used by the original
    # pointer binding. Their pixels and positions come from the same sprite list.
    captions = (0, 7, 14, 21, 30, 39)
    for row, index in enumerate(captions):
        if elements[index]['kind'] != 'sprite':
            raise ValueError('System root caption kind drift')
        elements[index]['target'] = row
    for row, (selection, arrow) in enumerate(zip(layout['selection'], layout['arrows'])):
        for index in (selection, arrow, arrow + 1):
            if not 0 <= index < len(elements):
                raise ValueError('System root selection index drift')
            elements[index]['selected_row'] = row
        for side, kind in enumerate(('sprite', 'mirror')):
            if elements[arrow + side]['kind'] != kind:
                raise ValueError('System root arrow kind drift')
            elements[arrow + side]['target'] = 6 + 2*row + side
    for setting, offset in enumerate(layout['choices']):
        elements[field(offset, 24, 16)]['value_setting'] = setting
    for offset in layout['modes']:
        elements[field(offset, 8, 0)]['variant_setting'] = 5

    def center(index):
        element = elements[index]
        if element['kind'] != 'panel':
            raise ValueError('System root hit panel kind drift')
        x, y, width, height = element['rect']
        table = sprites[element['first_sprite']:element['first_sprite']+9]
        left, top, right, bottom = table[0][5], table[0][6], table[2][5], table[6][6]
        return [x + left, y + top, width - left - right, height - top - bottom]

    for target, row in enumerate((0, 1, 2, 5), 20):
        index = captions[row] + 1
        elements[index].update(target=target, hit=center(index))
    for target, meter in enumerate(layout['meters'], 18):
        setting, baseline_offset, baseline, fill_offset, origin_offset, knob_offset, value_offset = meter
        base = field(baseline_offset, 16, 5)
        fill = field(fill_offset, 16, 5)
        origin = field(origin_offset, 4, 5)
        knob = field(knob_offset, 4, 0)
        number = field(value_offset, 16, 20)
        if fill != origin:
            raise ValueError('System root meter fill/origin ownership drift')
        elements[base]['rect'][2] = baseline
        elements[fill].update(value_setting=setting, value='fill')
        elements[knob].update(value_setting=setting, value='knob')
        elements[knob]['rect'][0] = elements[origin]['rect'][0]
        elements[number]['value_setting'] = setting
        panel = base - 1
        hit = center(panel)
        x = elements[origin]['rect'][0]
        if not hit[0] <= x or x + layout['extent'] > hit[0] + hit[2] or hit[3] <= 0:
            raise ValueError('System root meter interval leaves its source panel')
        hit[0], hit[2] = x, layout['extent']
        elements[panel].update(target=target, hit=hit)
    return {'elements': elements, 'sprites': sprites, 'choices': widgets['choice_sources'],
            'extent': layout['extent'], 'divisor': layout['divisor'], 'knob_bias': layout['knob_bias'],
            'numeric_font': font}


def system_page_binding(profile, image):
    # Title Options is a distinct call site of the same original wrapper.
    # Do not derive permission from an arbitrary extra return address.
    title_words = {2964912: 666760800, 2965080: 201650958, 2964804: 202061481, 2939556: 666761664}
    for address, word in title_words.items():
        if image.u32(address) != word:
            raise ValueError('Title Options source caller/frame drift')
    def u16(address): return int.from_bytes(image.read(address,2),"little")
    evidence = profile.menu_evidence
    proof = evidence['system_menu']['pc_page']
    spans = {s['name']: s for s in evidence['source_spans']}
    if set(proof['bodies']) != PAGE_BODY_NAMES or not PAGE_BODY_NAMES <= spans.keys():
        raise ValueError('System PC page complete consumer binding missing')
    for name, pin in proof['bodies'].items():
        s = spans[name]
        raw = image.read(int(s['begin'], 16), int(s['end'], 16) - int(s['begin'], 16))
        if sha(raw) != pin['source_sha256']:
            raise ValueError('System PC page complete source body drift: ' + name)
    info = inspect_system_menu(image, evidence)
    widgets = system_widget_binding(profile, image)

    def operand(name, index, opcode, rs, rt, signed=False):
        word = image.u32(int(spans[name]['begin'], 16) + index * 4)
        if (word >> 26, word >> 21 & 31, word >> 16 & 31) != (opcode, rs, rt):
            raise ValueError('System PC page operand form drift: ' + name)
        value = word & 0xffff
        return value - 0x10000 if signed and value & 0x8000 else value

    # Source instruction positions, not a second independent address table.
    row_offset = operand('selector_dimensions', 5, 41, 15, 6)
    flags_offset = operand('selector_reset', 0, 37, 4, 15)
    init_begin = int(spans['system_initializer']['begin'], 16)
    sites = {s['name']: int(s['address'], 16) for s in evidence['system_menu']['instruction_sites']}
    if operand('glyph_packet', 36, 9, 0, 15) != 0x156:
        raise ValueError('System native UI original glyph packet context drift')
    input_address = (operand('system_update', 21, 15, 0, 15) << 16) + operand(
        'system_update', 22, 9, 15, 14, True)
    # Retail System's normal plate, purple selection, bevel and mirrored arrows.
    # Bind the actual records and ensure their complete sprite tables are file-backed.
    chrome = [image.read(widgets['widgets'] + i * 48, 48) for i in (1, 2, 4, 5, 6)]
    for record, kind, sprites in zip(chrome, (11, 11, 25, 0, 3), (9, 9, 9, 1, 1)):
        descriptor, = struct.unpack_from('<I', record)
        if not descriptor or struct.unpack_from('<H', record, 12)[0] != kind:
            raise ValueError('System PC page original chrome widget drift')
        image.read(descriptor, 20 * sprites)
    # The large Sound panel is the authored information well, not another
    # option. Reuse its nine-slice plate and caption anchor, not the speaker art.
    sound = widgets['widgets'] + 40 * 48
    caption = widgets['widgets'] + 44 * 48
    if image.u32(sound) != struct.unpack_from('<I', chrome[0])[0] or u16(sound + 12) != 11:
        raise ValueError('System PC page original information well drift')
    help_layout = [u16(sound + 4), image.u32(sound + 16),
                   u16(caption + 4) - u16(sound + 4), u16(caption + 6) - u16(sound + 6)]
    # Widget 43 selects the three tall Sound-frame columns (not the speaker
    # widgets or its later variants). AT_CONFIG_PARTS has distinct 8-texel
    # cap bands; keep them at 1:1, resize only the middle in the draw consumer.
    edge = sound + 3 * 48
    source = image.u32(edge)
    if u16(edge + 12) != 25 or image.read(edge + 4, 8) != image.read(sound + 4, 8):
        raise ValueError('System Sound frame widget drift')
    columns = [struct.unpack('<10H', image.read(source + 20*i, 20)) for i in range(3)]
    height = image.u32(sound + 20)
    cap = 8
    if height <= 2*cap or any(
        col[0] != u16(image.u32(sound)) or col[2] != 0 or col[4] != height-1 or
        col[3]-col[1]+1 != col[5] or col[6] != height or any(col[7:]) for col in columns
    ):
        raise ValueError('System Sound frame source slice drift')
    frame = bytearray()
    for first, end in ((0,cap),(cap,height-cap),(height-cap,height)):
        for tex,u0,_,u1,_,width,_,z,x,y in columns:
            frame += struct.pack('<10H',tex,u0,first,u1,end-1,width,end-first,z,x,y)
    return {
        'global_pointer': widgets['global_pointer'], 'owner_bytes': info['owner_stack_bytes'],
        'stack_floor': (image.memory_end + 15) & ~15,
        'wrapper_caller': sites['dispatch_call'] + 8,
        'wrapper_return_offset': operand('system_wrapper', 4, 63, 29, 31),
        'init_continuation': init_begin + 15 * 4, 'init_caller': sites['init_call'] + 8,
        'update_continuation': sites['selector_update'] + 8,
        'update_caller': sites['update_call'] + 8,
        'prepare_continuation': widgets['continuation'],
        'selector_offset': info['selector_offset'], 'selected_offset': info['selected_index_offset'],
        'rows_offset': info['selector_offset'] + row_offset,
        'flags_offset': info['selector_offset'] + flags_offset,
        'input': input_address, 'widgets': widgets['widgets'], 'widget_bytes': widgets['widget_bytes'],
        'native_list_caller': int(spans['widget_pixel_wrapper']['begin'], 16) + 7 * 4,
        'fade': (operand('text_widget_constructor', 21, 15, 0, 15) << 16) +
                operand('text_widget_constructor', 22, 36, 15, 15, True),
        'root_skin': system_root_skin(image, widgets),
        'settings': widgets['settings'],
        'title_wrapper_caller': 0x2d3d4c,
        'pc_skin': [list(struct.unpack('<10h', sprite)) for sprite in (
            [image.read(struct.unpack_from('<I',record)[0]+20*j,20)
             for record,count in zip(chrome[:3],(9,9,3)) for j in range(count)] +
            [image.read(struct.unpack_from('<I',chrome[3])[0],20)] +
            [frame[j:j+20] for j in range(0,len(frame),20)])],
        'pc_origin_x': info['widget_template']['origin'][0],
        'pc_help': help_layout,
    }


def system_page_prefix(binding):
    def array(values):
        return '{' + ', '.join(array(value) if isinstance(value, list) else str(value) for value in values) + '}'

    skin = binding['root_skin']
    # The list and page continuations live in two translation units. Inline
    # constants give both consumers one static binding and one sprite inventory.
    lines = ['inline constexpr at1::pc_settings::Sprite at1_system_root_sprites[]{']
    lines.extend('    ' + array(sprite) + ',' for sprite in skin['sprites'])
    lines += ['};', 'inline constexpr at1::system_menu::Element at1_system_root_elements[]{']
    for element in skin['elements']:
        fields = []
        for name, value in element.items():
            rendered = ('at1::system_menu::PaintKind::' + value if name == 'kind' else
                        'at1::system_menu::ValueKind::' + value if name == 'value' else
                        array(value) if isinstance(value, list) else str(value))
            fields.append(f'.{name} = {rendered}')
        lines.append('    {' + ', '.join(fields) + '},')
    lines += ['};', 'inline constexpr ps2::at1_system_menu::PageBinding at1_system_page_binding{']
    for name, value in binding.items():
        if name == 'root_skin':
            rendered = ('{.elements = at1_system_root_elements, .sprites = at1_system_root_sprites, '
                        '.choices = {' + array(skin['choices']) + '}, '
                        f'.extent = {skin["extent"]}u, .divisor = {skin["divisor"]}u, '
                        f'.knob_bias = {skin["knob_bias"]}, .numeric_font = {skin["numeric_font"]}u' + '}')
        elif name == 'pc_skin':
            rendered = '{' + array(value) + '}'
        else:
            rendered = '{' + array(value) + '}' if isinstance(value, list) else f'{value}u'
        lines.append(f'    .{name} = {rendered},')
    return '\n'.join(lines + ['};', ''])


BINDINGS_HEADER = 'at1_ui_bindings.hpp'


def ui(plan, data, *, stages):
    """One decoded event plan; immutable UI data is compiled beside the units."""
    profile = active_profile()
    image = profile.validate(data)
    system = system_widget_binding(profile, image)
    page = system_page_binding(profile, image)
    menu = menu_draw_prefix(profile, image, system)
    # All three consumers share one definition of the recovered operand data.
    def shared(text):
        return (text.replace('namespace {', 'namespace ps2::ui_binding {')
                .replace('constexpr ', 'inline constexpr ')
                .replace('[[maybe_unused]] const bool', 'inline const bool'))
    header = ('#pragma once\n#include "at1_ui_text.hpp"\n'
              '#include "at1_help_layout.hpp"\n#include "at1_battle_numbers_source.hpp"\n' +
              shared(system_widget_prefix(system)) + shared(menu) +
              'namespace ps2::ui_binding {\n' + system_page_prefix(page) + r'''
inline bool enter(Cpu &c, std::uint32_t pc) {
    if (pc == 0x13233c && at1_ui_text::draw_menu_label(c, at1_main_labels,
            at1_system_labels, at1_item_names, at1_label_pairs) == 2) return true;
    return at1_ui_text::observe(c, pc) || at1_input_prompts::observe(
        c, pc, at1_ui_text::prompt_source_identity(c, pc));
}
inline bool leave(Cpu &c, std::uint32_t pc) {
    return at1_input_prompts::observe(c, pc) || at1_ui_text::observe(c, pc);
}
inline bool begin_dialogue(Cpu &c) {
    if (!at1_ui_text::begin_dialogue(c, at1_label_pairs)) return false;
    c.budget -= 2; // The retired initializer call and its cleared-count delay slot.
    return true;
}
inline bool help(Cpu &c) {
    if (!at1_help_layout::prepare(c)) return false;
    set32(c.r[4], c.r[29].w[0] + 464u);
    return true;
}
inline void widgets(Cpu &c) {
    if (!at1_system_menu::prepare_page(c, at1_system_menu_binding, at1_system_page_binding))
        at1_system_menu::prepare(c, at1_system_menu_binding);
}
inline bool numbers(Cpu &c) {
    const auto count = at1_battle_numbers_source::draw_list(c);
    if (count < 2) return false;
    set32(c.r[16], c.r[16].w[0] + (count - 1) * 48u);
    return true;
}
inline void publish_attack_caption(Cpu &c) {
    st32(c.r[18].w[0] + 16, c.r[16].w[0]);
    st32(c.r[18].w[0] + 72, c.r[20].w[0]);
    st32(c.r[18].w[0] + 120, c.r[20].w[0]);
}
inline void level(Cpu &c, unsigned setting) {
    set32(c.r[15], at1_system_menu::mouse_level(c, at1_system_page_binding, c.r[15].w[0] + 1u, setting));
}
inline void animate_attack_caption(Cpu &c) { c.r[4].d[0] = c.r[17].d[0]; }
}
''')
    plan.assets[BINDINGS_HEADER] = header.encode()
    page_arg = 'symbol:ps2::ui_binding::at1_system_page_binding'
    widget_arg = 'symbol:ps2::ui_binding::at1_system_menu_binding'
    pairs_arg = 'symbol:ps2::ui_binding::at1_label_pairs'

    def before(pc, callee, *args, result='continue', header='at1_ui_text.hpp'):
        plan.before(pc, image.u32(pc), header, callee, 'cpu', *args, result=result)

    def after(pc, callee, *args, result='continue', header='at1_ui_text.hpp'):
        plan.after(pc, image.u32(pc), header, callee, 'cpu', *args, result=result)

    def bound(pc, callee, *args, result='continue'):
        before(pc, callee, *args, result=result, header=BINDINGS_HEADER)

    # Rebuild the field vendor's response list from scratch on each opening.
    # The original appender reads the same count that the row builder consumes.
    if image.u32(0x2e4fa4) != 0x848f08ee or image.u32(0x2e481c) != 0x862608ee:
        raise ValueError('field-offer row-count operand drift')
    plan.before(0x2e4758, 0x27bdffd0, 'at1_field_offer.hpp',
                'ps2::at1_field_offer::begin_choices', 'word:4')

    for pc in (profile.address('ui.draw.begin'), profile.address('ui.measure.begin')):
        bound(pc, 'ps2::ui_binding::enter', 'pc', result='return_true')
    for pc in (profile.address('ui.draw.end'), profile.address('ui.measure.end')):
        bound(pc, 'ps2::ui_binding::leave', 'pc', result='return_true')
    before(profile.address('ui.measure.threshold'), 'ps2::at1_ui_text::observe', 'pc', result='return_true')
    before(profile.address('ui.prompt.sprite'), 'ps2::at1_input_prompts::observe', 'pc',
           result='return_true', header='at1_input_prompts.hpp')

    # Operands are captured after the *executed* JAL delay instruction, with
    # the caller's saved return and arguments already installed by the decoder.
    for pc in (0x314514, 0x315054, 0x315114, 0x317120, 0x3171e0, 0x315810,
               0x3145e4, 0x3167f4, 0x31ebb0, 0x31f474, 0x31fdd0,
               0x19bef8, 0x19bf4c, 0x19bf84, 0x19bf9c, 0x19c010, 0x2d942c, 0x2d94a8,
               0x1beaac, 0x2c52e0, 0x2db0d0, 0x2df5d4, 0x2df600, 0x2df6c8):
        after(pc + 4, 'ps2::at1_ui_text::observe', f'constant:{pc:X}')
    for pc in (0x314544, 0x315128, 0x3171f4, 0x315834, 0x3145ec, 0x3167fc,
               0x314a58, 0x316a90, 0x31ecf8, 0x31f6fc, 0x31fdf4,
               0x12d638, 0x12c320, 0x19be8c, 0x19bfb4, 0x19c018, 0x2c5344, 0x2db10c, 0x2df6d0):
        before(pc, 'ps2::at1_ui_text::observe', 'pc')
    before(0x132d70, 'ps2::at1_text_layout::reduce', result='jump_true:00132E24', header='at1_text_layout.hpp')
    bound(0x132370, 'ps2::ui_binding::begin_dialogue', result='jump_true:001323A8')
    before(0x131f64, 'ps2::at1_ui_text::dialogue_glyph', result='return_true', header=BINDINGS_HEADER)
    bound(0x1324d4, 'ps2::at1_ui_text::finish_dialogue', pairs_arg, result='jump_true:001324FC')
    bound(0x1171bc, 'ps2::ui_binding::help', result='call_true:00132AF0:001171BC')

    before(0x18be60, 'ps2::at1_ui_text::size_choice_caption')
    before(0x2b988c, 'ps2::at1_ui_text::size_attack_caption')
    bound(0x2b98e0, 'ps2::ui_binding::publish_attack_caption')
    plan.retire(0x2b99b4, 0x2b99dc, retired='trap')
    for pc in (0x2b99b4, 0x2b99bc, 0x2b99d8):
        plan.entry(pc, image.u32(pc), BINDINGS_HEADER, 'ps2::ui_binding::animate_attack_caption',
                   'cpu', result='jump:002B99DC')

    plan.replace(0x2cd860, 0x2cda3c, image.u32(0x2cd860), BINDINGS_HEADER,
                 'ps2::ui_binding::widgets', 'cpu', retired='trap')
    plan.entry(0x2cd898, image.u32(0x2cd898), BINDINGS_HEADER,
               'ps2::at1_system_menu::resume_widgets', 'cpu', widget_arg)
    for pc, method, result in ((0x2cdaa4, 'reserve_page', 'continue'),
                              (0x2cd35c, 'initialize_page', 'continue'),
                              (0x2cd458, 'update_page', 'jump_true:002CD84C'),
                              (0x2cda5c, 'decorate_page', 'continue')):
        bound(pc, 'ps2::at1_system_menu::' + method, page_arg, result=result)
    # Named texture ingress can yield; use the compiler's ordinary guest-call
    # continuation at the same admitted list boundary, before any native draw.
    if 'screen' in stages:
        plan.before(0x1163e4, image.u32(0x1163e4), BINDINGS_HEADER,
                    'ps2::at1_system_menu::prepare_native_list_texture', 'cpu', page_arg,
                    result='call_true:0010CB58:001163E4', first=True)
    bound(0x1163e4, 'ps2::at1_system_menu::draw_native_list', page_arg,
          result='jump_true:00116404')
    after(0x2cdb2c, 'ps2::at1_system_menu::release_page', page_arg, header=BINDINGS_HEADER)
    bound(0x1163e4, 'ps2::ui_binding::numbers', result='jump_true:001163F4')
    # The source supplies twelve pressed reads and their following tested mask.
    # Decode their PCs once; no generated load expression participates in admission.
    for pc in range(0x2cd43c, 0x2cd84c, 4):
        if image.u32(pc) == 0x8dcf0008:
            mask = image.u32(pc + 4) & 0xffff
            if image.u32(pc + 4) >> 16 != 0x31ef or mask not in (128, 32):
                raise ValueError('System pressed-read mask drift')
            plan.load(pc, image.u32(pc), BINDINGS_HEADER, 'ps2::at1_system_menu::mouse_pressed',
                      'cpu', page_arg, 'loaded', f'constant:{mask:X}')
    for pc, setting in ((0x2cd694, 4), (0x2cd74c, 3)):
        plan.replace(pc, pc + 4, image.u32(pc), BINDINGS_HEADER, 'ps2::ui_binding::level',
                     'cpu', f'constant:{setting:X}', result=f'jump:{pc+4:08X}', retired='trap', budget=1)
    if 'dialogue_pointer' in stages:
        for pc in (0x13f9e4, 0x13fcc0):
            # UI observed these before the already installed dialogue producer.
            plan.before(pc, image.u32(pc), 'at1_text_overlay.hpp', 'ps2::at1_text::observe_actor_anchor',
                        'cpu', 'pc', first=True)
    project = Path(__file__).resolve().parents[1]
    return {'input': {'format': 'at1-ui-unit-input-v2', 'elf_sha256': sha(data),
                      'profile_id': profile.name, 'profile_sha256': profile.profile_sha256},
            'source_profile': {'id': profile.name, 'sha256': profile.profile_sha256,
                               'path': UI_PROFILE_PATH.relative_to(project).as_posix(),
                               'validator_sha256': sha((project/'tools/game_source_bindings.py').read_bytes())},
            'module_sources': {name: sha((project/name).read_bytes()) for name in UI_INSTRUMENTATION_SOURCES},
            'system_widgets': {'binding': system}, 'system_page': {'binding': page},
            'assets': {BINDINGS_HEADER: sha(header.encode())}}


def names(plan, image):
    words = {0x116588: 0x27bdf750, 0x117da4: 0x8eaf0010}
    binding = retail_elf_binding(image, words)
    plan.before(0x116588, words[0x116588], 'at1_name_text.hpp',
                'ps2::at1_name_text::draw_high', 'cpu', result='return_true')
    plan.load(0x117da4, words[0x117da4], 'at1_name_text.hpp',
              'ps2::at1_name_text::frame_width_pixels', 'cpu', 'loaded')
    return {'elf': binding}


def labels(plan, image):
    from build_native_labels import profile, binding_header
    from native_service_plan import instruction
    p, digest = profile()
    name = 'at1_texture_label_bindings.hpp'
    boot = 'at1_texture_label_startup.hpp'
    plan.assets[name] = binding_header(image, p, digest).encode()
    plan.assets[boot] = ('#pragma once\n#include "' + name + '"\n'
        'namespace { [[maybe_unused]] const auto *const at1_label_boot = '
        '(ps2::at1_texture_labels::startup_binding = &at1_texture_label_binding); }\n').encode()
    plan.include(0x1147e8, instruction(image, 0x1147e8), name)
    plan.include(0x118b90, instruction(image, 0x118b90), boot)
    project = Path(__file__).resolve().parents[1]
    return {'input': {'elf_sha256': p['elf_sha256'], 'profile_sha256': digest},
            'profile_sha256': digest,
            'module_sources': {name: sha((project / name).read_bytes())
                               for name in (*TEXTURE_LABEL_NATIVE_SOURCES, 'native/at1_native_ui.hpp')},
            'source_bindings': {'caption_draw': '001147E8', 'startup': '00118B90'},
            'source_sprites': [s['sprite'] for s in p['labels']],
            'assets': {asset: sha(plan.assets[asset]) for asset in (name, boot)}}


def save_backgrounds(plan, image):
    pc, word = 0x134248, 0x0c04d0c1
    plan.before(pc, word, 'at1_save_phase_art.hpp', 'ps2::at1_save_phase_art::before_pack', 'cpu')
    binding = retail_elf_binding(image, {pc: word, pc + 4: 0x02e0202d})
    binding.update(decode_seam=f'{pc:08X}', owners=[f'res/IPU/SAVE_BG{i}.ipu' for i in (1, 2, 3)])
    header = 'native/at1_save_phase_art.hpp'
    return {'elf': binding, 'module_sources': {header: sha((Path(__file__).resolve().parents[1] / header).read_bytes())}}


def menu(plan, image, *, stages):
    from native_input_plan import keyboard
    from native_service_plan import instruction
    keyboard(plan)
    plan.branch(0x2d390c, 0x15e00008, 'input/desktop/coordinator.hpp',
                'ps2::at1_desktop_pointer::Coordinator::title_idle_complete', 'cpu')

    # Screen owns complete native authors in the final build. Prefix products
    # keep the original drawing loops and replace only their image calls.
    if 'screen' not in stages:
        header, owner = 'at1_backdrop_source.hpp', 'ps2::at1_backdrop_source::'
        plan.call(0x133c40, instruction(image, 0x133c40), header, owner + 'require_source')
        plan.call(0x1345d0, instruction(image, 0x1345d0), header, owner + 'publish_surface', 'cpu')
        for pc, register, old in ((0x1346ec, 19, True), (0x13474c, 19, False), (0x13484c, 16, False)):
            plan.call(pc, instruction(image, pc), header, owner + 'publish_band',
                      'cpu', f'word:{register}', f'constant:{int(old):08X}')
    for first, end in ((0x133d20, 0x133e94), (0x134d30, 0x13520c)):
        plan.retire(first, end, retired='trap')

    # These bytes are runtime self-modification witnesses, shared by every
    # native capture entry, rather than a second parser of generated C++.
    header = 'at1_native_capture_binding.hpp'
    lines = ['#pragma once', '#include "at1_native_capture_source.hpp"', 'namespace ps2::capture_binding {']
    for name, first, end in (('native_capture', 0x134420, 0x134590), ('bank_copy', 0x1348d0, 0x134964)):
        code = image[first - 0xff000:end - 0xff000]
        lines += [f'inline constexpr std::uint8_t {name}_code[]{{' + ','.join(map(str, code)) + '};',
                  f'inline constexpr ps2::at1_native_capture_source::CaptureGuard {name}_guards[]{{{{0x{first:x}u,{name}_code}}}};',
                  f'inline constexpr ps2::at1_native_capture_source::CaptureBinding {name}_binding{{{name}_guards}};']
    lines += ['}', 'using ps2::capture_binding::native_capture_binding;', 'using ps2::capture_binding::bank_copy_binding;']
    plan.assets[header] = ('\n'.join(lines) + '\n').encode()
    owner = 'ps2::at1_native_capture_source::'
    binding = 'symbol:ps2::capture_binding::'
    plan.replace(0x1344ac, 0x134538, instruction(image, 0x1344ac), header,
                 owner + 'capture_native_span', 'cpu', binding + 'native_capture_binding', result='jump:00134538')
    plan.before(0x1348ec, instruction(image, 0x1348ec), header,
                owner + 'copy_bank_prefix', 'cpu', binding + 'bank_copy_binding', 'constant:00000001')
    plan.before(0x134900, instruction(image, 0x134900), header,
                owner + 'copy_bank_chunk', 'cpu', binding + 'bank_copy_binding', result='jump_true:00134920')
    words = {int(event[1], 16): int(event[2], 16) for event in plan.feature_events}
    project = Path(__file__).resolve().parents[1]
    return {'elf': retail_elf_binding(image, words), 'desktop_modal': True, 'keyboard_only': True,
            'native_actions_replaced': False, 'native_screen': 'screen' in stages,
            'adapter_sources': {name: sha((project / name).read_bytes()) for name in DESKTOP_SOURCES},
            'assets': {header: sha(plan.assets[header])}}
