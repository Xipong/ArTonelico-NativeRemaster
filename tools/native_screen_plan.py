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


def boot(plan, image):
    header, namespace, owner = 'at1_graphics_boot_bindings.hpp', 'graphics_boot_binding', 'graphics_boot_source'
    plan.assets[header] = guard_asset(image, 'at1_graphics_boot_source.hpp', namespace, owner,
                                    ((0x106320, 0x10694c), (0x3351a8, 0x335e78)))
    for first, last, method in ((0x106388, 0x106570, 'prepare'),
                                (0x106584, 0x106768, 'initialize'),
                                (0x106844, 0x1068b4, 'begin_frame')):
        plan.replace(first, last, instruction(image, first), header, 'ps2::' + owner + '::' + method,
                     'cpu', 'symbol:ps2::graphics_boot_binding::binding', result=f'jump:{last:08X}')
    for first, last, method in ((0x106360, 0x106388, 'allocation_entry'),
                                (0x1067f8, 0x106800, 'finish_initialization')):
        plan.replace(first, last, instruction(image, first), 'at1_graphics_boot_source.hpp',
                     'ps2::graphics_boot_source::' + method, 'cpu', result=f'jump:{last:08X}', budget=1)
    plan.replace(0x10d21c, 0x10d254, instruction(image, 0x10d21c), 'at1_graphics_boot_source.hpp',
                 'ps2::graphics_boot_source::surface_descriptor', 'cpu', result='jump:0010D254')
    for first, last in ((0x1067a0, 0x1067c8), (0x1068c8, 0x1068ec),
                        (0x1068fc, 0x106904), (0x10d350, 0x10d388)):
        plan.skip(first, last, instruction(image, first), last)


# Direct and constructed callers of these retail SDK components are closed
# under the pinned source inventory. Keep the original live vblank callbacks,
# file I/O DMA, and vector math adjoining these ranges.
FONT_RANGES = ((0x14d7f4, 0x14db60), (0x14e0ec, 0x14e794), (0x14edbc, 0x14eea0),
               (0x340360, 0x341c40), (0x342988, 0x342ce0))
MATERIAL_RANGES = ((0x33d6e0, 0x33d9d0), (0x33ebf0, 0x33ec78),
                   (0x33efc0, 0x33f088), (0x33f170, 0x33f350))
VRAM_RANGES = ((0x10063c, 0x101a50), (0x150948, 0x150a08), (0x32fc18, 0x330100))
SDK_RANGES = ((0x10694c, 0x106a0c), (0x14fd2c, 0x14fda8), (0x161bc0, 0x161da8),
              (0x32d100, 0x32e770), (0x32fae0, 0x32fc18), (0x330100, 0x334000),
              (0x3340b8, 0x335e78), (0x33dd00, 0x33e200), (0x33e340, 0x33e4c0))
# No external callable entries. 0x899c3c contains atlas data, not a callback
# to 1102f4. Live callback authors 110080, 1115e8, 1116b8 remain outside.
CLOSED_AUTHORS = ((0x1102f4, 0x1104e8), (0x11074c, 0x1115e8), (0x111788, 0x111844),
                  (0x111d2c, 0x111f58), (0x112538, 0x112a78), (0x116068, 0x1162ac),
                  (0x11bcc8, 0x11c518), (0x11c540, 0x11d1ec), (0x11d270, 0x11d728),
                  (0x1232ac, 0x123408), (0x1cbdac, 0x1cc1ec), (0x32eb28, 0x32ec00),
                  (0x32f710, 0x32fae0), (0x33d2a8, 0x33d6e0), (0x33d9d0, 0x33dc68),
                  (0x33ec78, 0x33ef60), (0x33f088, 0x33f170), (0x33e200, 0x33e340),
                  (0x33e4c0, 0x33eb50))


def retire_graphics(plan, image):
    for first, last in FONT_RANGES + MATERIAL_RANGES + VRAM_RANGES + SDK_RANGES + CLOSED_AUTHORS:
        plan.retire(first, last, retired='trap')
    # Only the profiling thread's private background-color MMIO disappears.
    for pc, opcode in ((0x39f02c, 0x3c121200), (0x39f040, 0x365200e0),
                       (0x39f064, 0xfe420000), (0x39f078, 0xfe400000)):
        plan.discard(pc, opcode)
    # Remove just the old pool call and slot from each live owner.
    for first, resume in ((0x107b5c, 0x107b64), (0x1527d0, 0x1527d8), (0x152b7c, 0x152b84),
                          (0x1537e4, 0x15380c), (0x154138, 0x154140), (0x183d30, 0x183d38),
                          (0x2ce754, 0x2ce78c), (0x2cecc8, 0x2cecd0)):
        plan.before(first, instruction(image, first), 'at1_resource_lifecycle_source.hpp',
                    'ps2::resource_lifecycle_source::authenticate')
        plan.skip(resume - 8, resume, instruction(image, resume - 8), resume)
    header, owner = 'at1_graphics_sdk_source.hpp', 'ps2::graphics_sdk_source::'
    for pc in (0x14ce04, 0x14ef5c, 0x30c354, 0x335fb8):
        plan.before(pc, instruction(image, pc), header, owner + 'require_source')
    for first, last in ((0x14ce18, 0x14ce24), (0x14ef7c, 0x14ef90), (0x30c354, 0x30c360)):
        plan.skip(first, last, instruction(image, first), last, budget=(last - first) // 4)
    plan.replace(0x335fd4, 0x335fdc, instruction(image, 0x335fd4), header,
                 owner + 'retain_plugin', 'cpu', result='jump:00335FDC', budget=2)
    plan.discard(0x335fdc, 0x0040382d)
    for pc in (0x336038, 0x3360a0):
        plan.instruction(pc, 0xdce20038, header, 'ps2::graphics_boot_source::model_attributes', result='word:2')


def screen(plan, image):
    materials(plan, image)
    font(plan, image)
    surface_geometry(plan, image)
    cadence(plan, image)
    boot(plan, image)
    retire_graphics(plan, image)
