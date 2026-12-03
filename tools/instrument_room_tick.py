"""Use the room's authored activity and timer events to admit simulation work."""

import re

from instrument_scene_units import block, sha


API = 'ps2::at1_room_tick_source::'
SPANS = {
    'unit_002C.cpp': (
        (0x1B0834, 0x1B09DC,
         '24ee50d4cced9dc54dd4c8eeee77f860fb01e91c0a233017c4165503be446e01',
         '8afe216995186f0224a24eeb9e5fc1a2ef23e31d2aa1f74329f499567a8dc802'),
        (0x1B0DCC, 0x1B0FC0,
         '85dc87d3e18c98cc9b89c29168a60e0d1bc732d8f5d1ed0fa4169ec15b91e7a7',
         '24ef05a61dce02ad8379c5c93349ae79b17da0086e73540dc51b0befbf07fb48'),
        (0x1B2230, 0x1B2420,
         'a155b400a0d861b701157a71eebc5e6bfb9f151eb0c590877135be4716d37b11',
         '0b283315116f305477fe2a69463d06a9030b2ee6d346a50813e5404192e58e6a'),
        (0x1B2A2C, 0x1B2D50,
         'a27d2a44a2310b100fd03cde32c6dfa6699dc021a14f08fcc504287d53eb9d67',
         'd9423eb4bbc0d86389f76950e0b0cb313d20e483c96849417d49cd95b12f0bce'),
        (0x1B3658, 0x1B36C0,
         '8ed3a5587f08fbf28b62d75e38031468aa88307a1bf3c0d9d9646a5dd4a11321',
         '5d392b207c9bce1f2f2840c6a3037d481afc7bdfe21b3b7493c98158c789cc2e'),
    ),
    'unit_002E.cpp': (
        (0x1B8BD8, 0x1B8EA0,
         '380a2e2aac07e81536ab3e498ca6ba7b519bbac4590a580cce5174a9bebc07d3',
         '907e519b13a15ad0d107fffb231e892eac107d2e55f279850ef57fff6a418183'),
        (0x1B90E0, 0x1B9FD0,
         '733d5f2da53b8e2139a4d564e7276141dd563f22e778be82d2cd4c962060b31e',
         '9550c159ce501b27500c5e7f19105d471d5ba204d19b93f3d6096ca3c45e2df0'),
        (0x1B9FD0, 0x1BA0AC,
         '8d14226254a5d5d8965ecea37ec68fd0c71cecdcd51d7c352e9bb1f88487245d',
         'e8a1ba946794fa07340bc059b75390058ded209522f5f341d4d78bff86f35cd9'),
        (0x1BA474, 0x1BB2F4,
         '303c91deaab1119ab70900eec752d1d69e7a4a9d10a03be43a278af5fe75de71',
         '8c48e501cec30621685b7ea5eb65f4e130b61cfc172d13a66714a6ee08cbacbb'),
    ),
    'unit_002F.cpp': (
        (0x1BD84C, 0x1BED44,
         'dcb1d884824383a0c8990a7c91bafd14a4e4448d75a0878eee4613f8c2fbf916',
         'af29b0de22eaecf87379b7385dda99e8b92cbd6790a802837fe35c0e810f8e76'),
        (0x1BFD00, 0x1BFFCC,
         'acd32ea4ae8b7491f32920f3c0fc2aef122ad58ce9f3f3bb7f34f743ebf2c0a4',
         '60cd0cf0810de66319bc0453dbc300214f8359c290dc34776f7dcc2cb9b1d5e8'),
        (0x1BFFCC, 0x1BFFF8,
         '42da786fcec74ba60547b96dd258d3354ec1e73795f40b0f3455b450fcbd9dd5',
         '7fc5eae3cb3995ff9bcd895fbb0f62ecd2cb6b27456b6b1885d509fd8f1b8578'),
    ),
    'unit_0030.cpp': (
        (0x1C04E0, 0x1C0510,
         'd58894541f268c07346d5a1be88183d063b76ccdc5acc4b6eb527cdf7ded98db',
         'ec8076f810930c77a723ee1cc44c7a8230c02aa37014a950beb35e7856243e24'),
    ),
    'unit_0032.cpp': (
        (0x1C8E40, 0x1C98D0,
         'e1fe5cd2c84f9248c853c3795c9ec0a44b40ca1ea54aedfbd0e0f02b3256b031',
         '7861fe0bebebf7dbb8312500f30b2eb06b93880e44be5f8808629153a9f81f8e'),
        (0x1CB0C8, 0x1CB284,
         'aed56040cdf3ad05886d979f989472147ec1bc7ccadfe30f0070d7175ef78e31',
         '798e659996e1f4653b4d643a7f88e93f365d3fd3bf0a9f898c9b82bc77efaf49'),
    ),
}
FLAGS = {
    'unit_002C.cpp': (0x1B0894, 0x1B0950, 0x1B2334, 0x1B2B04, 0x1B2B64, 0x1B2C9C, 0x1B2CFC, 0x1B36B0),
    'unit_002E.cpp': (0x1B9574, 0x1B95F4),
    'unit_002F.cpp': (0x1BDC20, 0x1BDFBC, 0x1BE9A8, 0x1BEAB4, 0x1BED08, 0x1BFF8C, 0x1BFFCC),
    'unit_0030.cpp': (0x1C04E0,),
    'unit_0032.cpp': (0x1C8F54, 0x1C95E8, 0x1C9704),
}
ANCHOR = (0x1BA518, 0x1BA570, 0x1BA5C8, 0x1BA620, 0x1BA67C, 0x1BA6D8, 0x1BA72C,
          0x1BA858, 0x1BA8F8, 0x1BA998, 0x1BAA38, 0x1BAADC, 0x1BAB80, 0x1BAC1C)
MOTION_EVENTS = {
    'unit_002C.cpp': ((0x1B239C, 'ld32(c.r[29].w[0] + 8u)'), (0x1B3678, 'c.r[19].w[0]')),
    'unit_002E.cpp': ((0x1BAD64, 'c.r[18].w[0]'), (0x1BAD6C, 'c.r[19].w[0]')),
    'unit_002F.cpp': ((0x1BFD0C, 'c.r[19].w[0]'), (0x1BFE24, 'c.r[19].w[0]'),
                     (0x1BFE50, 'c.r[19].w[0]')),
}
TABLES = {
    0x989DC0: (0x1383AC, 0x1383BC, 0x1383CC, 0x1383DC, 0x1383EC, 0x13840C, 0x1383FC),
    0xA10398: (0x1BB2DC, 0x1BB2DC, 0x1BB12C, 0x1BB13C, 0x1BB14C, 0x1BB14C,
               0x1BB14C, 0x1BB1A0, 0x1BB278, 0x1BB2DC, 0x1BB2DC),
}


def substitute(source, before, after):
    if source.count(before) != 1:
        raise ValueError(f'room tick source mismatch for {before!r}')
    return source.replace(before, after)


def after_label(source, pc, line):
    label = f'L_{pc:08X}:\n'
    return substitute(source, label, label + '    ' + line + '\n')


def rewrite_stores(source, pc, pattern, replacement):
    label = f'L_{pc:08X}:\n'
    begin = source.index(label) + len(label)
    end = source.index('\nL_', begin)
    contents, count = re.subn(pattern, replacement, source[begin:end])
    if not count:
        raise ValueError(f'missing room author at {pc:08X}')
    return source[:begin] + contents + source[end:]


def native_room_tick(source):
    original = block(source, 0x1B0DCC, 0x1B0FC0)
    entry = original[:original.index('    c.r[16].d[0] = 0ull + 0ull;')]
    update_call = next(line for line in original.splitlines() if '0x001BAE6Cu' in line)
    rng_call = next(line for line in original.splitlines() if '0x003D5F00u' in line)
    sound_call = next(line for line in original.splitlines() if '0x00170BE0u' in line)
    restored_registers = original[original.index('L_001B0F9C:\n'):]
    native = f'''{entry}    set32(c.r[16], 0);
    c.budget -= 12;
L_001B0DFC:
    if ({API}seek_update(c)) return;
    if (c.r[16].w[0] == {API}end) goto L_001B0E30;
    set32(c.r[4], {API}active_room_objects.at(c.r[16].w[0]));
    st32(c.r[29].w[0] + 56u, c.r[4].w[0]);
    set32(c.r[16], c.r[16].w[0] + 1u);
    c.budget -= 6;
{update_call}
L_001B0E14:
    {API}changed(ld32(c.r[29].w[0] + 56u));
    c.budget -= 3;
    if (c.r[16].w[0] < {API}end) {{
        if (c.budget < 0 && preempt(c)) {{ c.pc = 0x001B0DFCu | kUnwind; return; }}
        goto L_001B0DFC;
    }}
L_001B0E30:
    c.budget -= 4;
    if (static_cast<std::int16_t>(ld16(0x00A7A7C8u)) > 0) {{
        c.r[16].d[0] = ld64(c.r[29].w[0]);
        goto L_001B0FA0;
    }}
    set32(c.r[16], 0);
    set32(c.r[7], 0);
    set32(c.r[8], 0);
    set32(c.r[12], 0);
    c.budget -= 12;
L_001B0E60:
    if ({API}seek_ambient(c)) return;
    if (c.r[16].w[0] < {API}end) {{
        {API}record_ambient(c, c.r[16].w[0], c.r[16].w[0] + 1);
        if ({API}advance_ambient(c.r[16].w[0], c.budget)) set32(c.r[7], 1);
        set32(c.r[16], c.r[16].w[0] + 1u);
        if (c.r[16].w[0] < {API}end) {{
            if (c.budget < 0 && preempt(c)) {{ c.pc = 0x001B0E60u | kUnwind; return; }}
            goto L_001B0E60;
        }}
    }}
    c.budget -= 2;
    if (!c.r[8].w[0]) {{
        c.r[16].d[0] = ld64(c.r[29].w[0]);
        goto L_001B0FA0;
    }}
    c.budget -= 2;
    if (c.r[7].w[0]) goto L_001B0F9C;
    set32(c.r[16], c.r[12].w[0] + 1u);
    c.budget -= 6;
L_001B0F10:
    c.budget -= 2;
{rng_call}
L_001B0F18:
    {{
        const auto rng = static_cast<std::int32_t>(c.r[2].w[0]) >> 8;
        const auto slot = static_cast<unsigned>(rng % static_cast<int>(c.r[16].w[0]));
        const auto object = {API}active_room_objects.at(slot);
        const bool eligible = {API}room_tick.ambient.at(slot);
        c.budget -= 10 + (object ? 6 : 0) + ({API}room_tick.enabled.at(slot) ? 6 : 0);
        if (!eligible) {{
            if (c.budget < 0 && preempt(c)) {{ c.pc = 0x001B0F10u | kUnwind; return; }}
            goto L_001B0F10;
        }}
        // The last eligible slot owns the cooldown even if a different slot
        // supplied the position. Rejection sampling advances the shared RNG.
        const auto timer = c.r[21].w[0];
        {API}write_ambient_timer(timer, static_cast<std::uint8_t>(ld8(timer) + 1u));
        set32(c.r[5], object + 32u);
        set32(c.r[4], 144);
        c.budget -= 11;
    }}
{sound_call}
{restored_registers}'''
    return substitute(source, original, native)


def native_admission(source):
    original = block(source, 0x1BAE6C, 0x1BB2F4)
    native = original.replace(
        '    c.budget -= 2;\n    { c.r[31].sd[0] = static_cast<std::int32_t>(0x001BAED0u);',
        f'    if (!{API}start_attachment(c.r[16].w[0])) {{ c.budget -= 12; goto L_001BAED0; }}\n'
        '    c.budget -= 2;\n    { c.r[31].sd[0] = static_cast<std::int32_t>(0x001BAED0u);')
    native = after_label(native, 0x1BAED0, f'if (!{API}admit_motion(c, c.r[16].w[0])) goto L_001BAED8;')
    native = after_label(native, 0x1BB0FC, f'if (!{API}admit_visual(c, c.r[16].w[0], c.r[15].d[0])) goto L_001BB2DC;')
    native = substitute(native, '    st128((c.r[14].w[0]) & ~15u, c.r[8]);\n',
                        '    st128((c.r[14].w[0]) & ~15u, c.r[8]);\n'
                        '    ps2::at1_room_volume_index::index.changed(c.r[16].w[0]);\n'
                        f'    {API}changed(c.r[16].w[0], true);\n')
    return substitute(source, original, native)


def validate(files, image):
    if image.u32(0x199760) != 0x0C06C373:
        raise ValueError('room tick caller drift at 0x199760')
    for address, expected in TABLES.items():
        if tuple(image.u32(address + i * 4) for i in range(len(expected))) != expected:
            raise ValueError(f'room tick dispatch table drift at {address:08X}')
    for unit, spans in SPANS.items():
        source = files[unit].decode()
        for lo, hi, aot, elf in spans:
            if sha(block(source, lo, hi).encode()) != aot or sha(image.read(lo, hi-lo)) != elf:
                raise ValueError(f'room tick source drift at {lo:08X}')


def instrument_unit(source, unit):
    for pc in FLAGS.get(unit, ()):
        source = rewrite_stores(source, pc, r'st64\(\((c\.r\[\d+\]\.w\[0\]) \+ 176u\), ',
                                rf'{API}write_flags(\1, ')
    for pc, owner in MOTION_EVENTS.get(unit, ()):
        source = after_label(source, pc, f'{API}changed({owner});')

    if unit == 'unit_002C.cpp':
        source = native_room_tick(source)
        old = block(source, 0x1B2360, 0x1B239C)
        new = substitute(old, '    c.r[15].d[0] = c.r[4].sd[0] < 256ll ? 1ull : 0ull;\n',
                         '    st32(c.r[29].w[0] + 8u, 0u);\n'
                         '    c.r[15].d[0] = c.r[4].sd[0] < 256ll ? 1ull : 0ull;\n')
        new = substitute(new, '    set32(c.r[4], c.r[5].w[0] + 48u);\n',
                         '    st32(c.r[29].w[0] + 8u, c.r[5].w[0]);\n'
                         '    set32(c.r[4], c.r[5].w[0] + 48u);\n')
        source = substitute(source, old, new)
    elif unit == 'unit_002E.cpp':
        source = native_admission(source)
        source = rewrite_stores(source, 0x1B8DC0, r'st8\(\((c\.r\[15\]\.w\[0\] \+ 33u)\), ',
                                rf'{API}write_ambient_timer(\1, ')
        for pc in ANCHOR:
            writer = 'write_extent' if pc <= 0x1BA72C else 'write_anchor'
            source = rewrite_stores(source, pc,
                                    r'st32\(\((c\.r\[(?:4|18|19)\]\.w\[0\]) \+ (4|8|12|16|20|24)u\), ',
                                    rf'{API}{writer}(\1, \2u, ')
        # The paired-door command writes both records before either callback.
        source = after_label(source, 0x1BAC20,
                             'ps2::at1_room_volume_index::index.changed(c.r[18].w[0]);\n'
                             '    ps2::at1_room_volume_index::index.changed(c.r[19].w[0]);')
        for pc, owner in ((0x1BA094, 17), (0x1B9FB0, 18), (0x1BADC0, 4)):
            source = after_label(source, pc, f'{API}changed(c.r[{owner}].w[0], true);')
    elif unit == 'unit_002F.cpp':
        source = rewrite_stores(source, 0x1BD878,
                                r'st32\(\((c\.r\[16\]\.w\[0\]) \+ (4|8|12|16|20|24)u\), ',
                                rf'{API}write_anchor(\1, \2u, ')
        store = f'    {API}write_anchor(c.r[16].w[0], 24u, c.f[22]);\n'
        source = substitute(source, store, store + '    ps2::at1_room_volume_index::index.changed(c.r[16].w[0]);\n')
    elif unit == 'unit_0032.cpp':
        for pc in (0x1CB0C8, 0x1CB114, 0x1CB1FC, 0x1CB248, 0x1CB278):
            source = rewrite_stores(source, pc,
                                    r'st32\(\((c\.r\[(?:4|16)\]\.w\[0\]) \+ (224|228)u\), ',
                                    rf'{API}write_attachment_progress(\1, \2u, ')
        source = rewrite_stores(source, 0x1C91A8, r'st32\(\((c\.r\[16\]\.w\[0\]) \+ (160)u\), ',
                                rf'{API}write_anchor(\1, \2u, ')
    return '#include "at1_room_tick_source.hpp"\n' + source
