"""Screen source owners compiled directly at decoded retail instructions."""
from aot_stage import ELF_VMA_BIAS
from native_service_plan import instruction


MATERIALS = (
    (0x10de48, 0x10ded4, None), (0x10ded4, 0x10df5c, None),
    (0x10df5c, 0x10e02c, 'texture_alpha'), (0x10e02c, 0x10e0f0, 'fog_color'),
    (0x10e0f0, 0x10e194, None), (0x10e194, 0x10e264, 'palette_window'),
    (0x10e264, 0x10e3b4, None), (0x10e490, 0x10e5ec, 'clamp'),
    (0x10e5ec, 0x10e6b8, 'filter'), (0x10e6b8, 0x10e79c, 'blend'),
    (0x10e79c, 0x10e8f8, 'test_depth'), (0x10e8f8, 0x10e9d0, 'depth_write'),
    (0x10e9d0, 0x10eb08, 'scissor'), (0x10eb08, 0x10eba8, None),
    (0x10eba8, 0x10ec34, None), (0x10ed5c, 0x10ee70, None),
    (0x10ee70, 0x10efac, 'line'), (0x10efac, 0x10f0e8, None),
)



def guard_asset(image, header, namespace, owner, guards):
    """One immutable source witness, shared by every translation-unit consumer."""
    lines = ['#pragma once', f'#include "{header}"', f'namespace ps2::{namespace} {{']
    for i, (first, last, *_) in enumerate(guards):
        data = image[first - ELF_VMA_BIAS:last - ELF_VMA_BIAS]
        lines.append(f'inline constexpr std::uint8_t code_{i}[]={{' + ','.join(map(str, data)) + '};')
    lines.append(f'inline constexpr {owner}::Guard guards[]={{')
    for i, (first, _, *fields) in enumerate(guards):
        extras = ''.join(',' + str(field).lower() for field in fields)
        lines.append(f'{{0x{first:x}u,code_{i}{extras}}},')
    lines += ['};', f'inline constexpr {owner}::Binding binding{{guards}};', '}']
    return ('\n'.join(lines) + '\n').encode()



def materials(plan, image):
    header, namespace = 'at1_screen_material_bindings.hpp', 'screen_material_binding'
    guards = [(first, last, False) for first, last, method in MATERIALS if method]
    guards.append((0x94b1e0, 0x94b2e0, True))
    plan.assets[header] = guard_asset(image, 'at1_screen_material_source.hpp', namespace,
                                    'screen_material_source', guards)
    for first, last, method in MATERIALS:
        plan.retire(first, last, retired='trap')
        if method:
            plan.entry(first, instruction(image, first), header, 'ps2::screen_material_source::' + method,
                       'cpu', 'symbol:ps2::screen_material_binding::binding')



def font(plan, image):
    header, owner = 'at1_font_source.hpp', 'ps2::at1_font_source::'
    for first, last, method, budget in (
            (0x10f6b8, 0x10f7cc, 'bar', 48),
            (0x11a000, 0x11a1cc, 'numbers', 0),
            (0x131c5c, 0x131ef0, 'glyphs', 0),
            (0x132958, 0x1329d8, 'rectangle', 20)):
        plan.replace(first, last, instruction(image, first), header, owner + method,
                     'cpu', result=f'jump:{last:08X}', budget=budget)
    for pc in (0x119f44, 0x119f48, 0x119f50):
        plan.discard(pc, instruction(image, pc))



def surface_geometry(plan, image):
    header, owner = 'at1_surface_geometry_source.hpp', 'ps2::at1_surface_geometry_source::'
    for first, last, strip in ((0x1119f0, 0x111b00, False), (0x111f58, 0x1120b8, True)):
        plan.replace(first, last, instruction(image, first), header, owner + 'draw', 'cpu',
                     f'constant:{int(strip)}')
    plan.before(0x1122a8, instruction(image, 0x1122a8), header, owner + 'captured_indexed_quad',
                'cpu', result='return_true')
    plan.replace(0x11234c, 0x112538, instruction(image, 0x11234c), header,
                 owner + 'finish_indexed_quad', 'cpu')



def cadence(plan, image):
    header, owner = 'at1_game_cadence.hpp', 'ps2::at1_game_cadence::'
    for first, last, method, entries in (
            (0x10681c, 0x10682c, 'quota', (0x10681c,)),
            (0x106a0c, 0x106b6c, 'finish', (0x106b50, 0x106a98, 0x106aa8, 0x106adc, 0x106ae4, 0x106b3c)),
            (0x106b6c, 0x106c68, 'finish', (0x106b6c,)),
            (0x13a124, 0x13a178, 'campaign', (0x13a124, 0x13a12c, 0x13a150, 0x13a170)),
            (0x33dc68, 0x33dd00, 'wait', (0x33dc68, 0x33dc94))):
        plan.retire(first, last, retired='trap')
        for pc in entries:
            args = ('cpu',) if method == 'quota' else ('cpu', 'pc')
            if method == 'finish':
                args += ('depth',)
            plan.entry(pc, instruction(image, pc), header, owner + method, *args)
    for first, last in ((0x343450, 0x343480), (0x343570, 0x3436a8)):
        plan.retire(first, last, retired='trap')
    plan.before(0x106788, instruction(image, 0x106788), 'at1_frame_finish_source.hpp',
                'ps2::frame_finish_source::authenticate')
    plan.replace(0x106788, 0x106794, instruction(image, 0x106788), header, owner + 'start_scan',
                 result='jump:00106794', budget=3)
    plan.replace(0x14eea0, 0x14eeac, instruction(image, 0x14eea0), header, owner + 'publish_scan_interrupt',
                 'cpu', result='jump:0014EEAC', budget=3)
    plan.replace(0x183dc4, 0x183dcc, instruction(image, 0x183dc4), header, owner + 'seed_scan_counter',
                 'cpu', result='jump:00183DCC', budget=2)



def screen(plan, image):
    materials(plan, image)
    font(plan, image)
    surface_geometry(plan, image)
    cadence(plan, image)
