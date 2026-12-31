"""Screen source owners compiled directly at decoded retail instructions."""
from aot_stage import ELF_VMA_BIAS, retail_instruction as instruction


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
    world_map_timing(plan)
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


def world_map_timing(plan):
    header, owner = 'at1_world_map_timing.hpp', 'ps2::world_map_timing::'
    # Keep the retail call and saved/restored period. Replace only the
    # world map setup delay slot, not the general quota setter.
    plan.instruction(0x2CEF04, 0x24050002, header, owner + 'picture_period', result='word:5')
    plan.instruction(0x2CFF2C, 0x240F0014, header, owner + 'camera_steps', result='word:15')
    plan.load(0x2CEFC0, 0x8CAD7B10, header, owner + 'gradient_steps', 'loaded')
    for pc, word in ((0x2D0570, 0x1000000D), (0x2D0598, 0x10000003)):
        plan.before(pc, word, header, owner + 'minimap_step', 'cpu')
    plan.before(0x2D00D0, 0x4BC52128, header, owner + 'zoom_step', 'cpu')
    plan.before(0x2D0010, 0x0C051A8C, header, owner + 'exit_fade_step', 'cpu')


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
# The only code pointer table in the placement closure (94AFA4..94B058)
# is read at 10C084, inside the closure. 10C8D4 still owns descriptor retirement.
PLACEMENT_RANGES = ((0x10b248, 0x10c5d8), (0x10c7a0, 0x10c8d4), (0x10c9e4, 0x10ca18),
                    (0x10cf40, 0x10d0b0), (0x10d148, 0x10d1ec))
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
    for first, last in FONT_RANGES + MATERIAL_RANGES + VRAM_RANGES + SDK_RANGES + CLOSED_AUTHORS + PLACEMENT_RANGES:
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


def texture_lifetime(plan, image):
    header, owner = 'at1_texture_manager.hpp', 'ps2::at1_texture_manager::'
    plan.before(0x10c5d8, instruction(image, 0x10c5d8), header, owner + 'require_manager_source', first=True)
    plan.replace(0x10c5f8, 0x10c638, instruction(image, 0x10c5f8), header,
                 owner + 'finish_source_reset', 'cpu')
    plan.replace(0x10c8d4, 0x10c9e4, instruction(image, 0x10c8d4), header,
                 owner + 'retire_indexed_source', 'cpu', result='guest_return', budget=12)
    for first, last, budget in ((0x10cbb8, 0x10cbc0, 2), (0x113c28, 0x113c30, 2),
                                (0x19ee3c, 0x19ee48, 3)):
        plan.replace(first, last, instruction(image, first), header, owner + 'source_loaded',
                     'cpu', result=f'jump:{last:08X}', budget=budget)
    plan.skip(0x183cf4, 0x183cfc, instruction(image, 0x183cf4), 0x183cfc, budget=2)
    for pc in (0x113e74, 0x113e88):
        plan.instruction(pc, instruction(image, pc), header, owner + 'select_palette', 'word:12', 'word:5')


def texture_construction(plan, image):
    header, owner = 'at1_texture_construction_source.hpp', 'ps2::texture_construction_source::'
    for first in (0x109a8c, 0x109c24, 0x109d88, 0x109e94, 0x10a064, 0x10a234):
        plan.before(first, instruction(image, first), header, owner + 'begin', 'word:5',
                    f'constant:{int(first < 0x109f70)}')
    plan.before(0x10ae48, instruction(image, 0x10ae48), header, owner + 'authenticate')
    plan.retire(0x10ca18, 0x10caa8, retired='trap')
    plan.discard(0x109b0c, instruction(image, 0x109b0c))
    for first in (0x109b04, 0x109de4, 0x10a124):
        plan.skip(first, first + 8, instruction(image, first), first + 8, budget=2)
    for first, last, register, converted, plain, budget in (
            (0x109b60, 0x109b90, 18, 0x109b90, 0x109bf8, 2),
            (0x109cec, 0x109d24, 17, 0x109d24, 0x109d5c, 3)):
        plan.replace(first, last, instruction(image, first), header, owner + 'conversion_target',
                     f'word:{register}', f'constant:{converted:X}', f'constant:{plain:X}',
                     result=f'select:{converted:08X},{plain:08X}', budget=budget)
    for first, last, budget in ((0x109ba0, 0x109bf8, 0), (0x109d34, 0x109d5c, 0),
                                (0x109dec, 0x109e74, 1), (0x109ef0, 0x109f50, 1)):
        plan.skip(first, last, instruction(image, first), last, budget=budget)
    for first, last, register, budget in ((0x10a12c, 0x10a1dc, 16, 32),
                                         (0x10a2f4, 0x10a388, 16, 26),
                                         (0x10b07c, 0x10b0d8, 17, 23)):
        plan.replace(first, last, instruction(image, first), header, owner + 'configure_sampler',
                     f'word:{register}', result=f'jump:{last:08X}', budget=budget)
    for first, last, method, args, budget in (
            (0x10a1dc, 0x10a214, 'constructed_image', ('cpu',), 3),
            (0x10ae9c, 0x10aee8, 'begin_palette_conversion', ('cpu',), 3),
            (0x10b050, 0x10b078, 'grow_palette', ('word:17',), 4),
            (0x10b0e0, 0x10b144, 'adopt_converted_palette', ('cpu',), 3)):
        plan.replace(first, last, instruction(image, first), header, owner + method, *args,
                     result=f'jump:{last:08X}', budget=budget)
    plan.after(0x109bfc, instruction(image, 0x109bfc), header, owner + 'palette',
               'cpu', 'word:16', 'word:18', 'word:20')
    plan.after(0x109e74, instruction(image, 0x109e74), header, owner + 'palette',
               'cpu', 'word:16', 'word:18', 'constant:1')
    plan.after(0x10b144, instruction(image, 0x10b144), header, owner + 'finish_palette_conversion', 'cpu')


def callback_lines(plan, image):
    for first, last, vertical in ((0x1115e8, 0x1116b8, False), (0x1116b8, 0x111788, True)):
        plan.replace(first, last, instruction(image, first), 'at1_callback_screen_source.hpp',
                     'ps2::callback_screen_source::line', 'cpu', f'constant:{int(vertical)}')


def screen_records(plan, image):
    # Keep both retail backedges as the scalar and scheduler boundaries.
    header, owner = 'at1_primitive_source.hpp', 'ps2::at1_primitive_source::'
    plan.before(0x12ec3c, 0x01e47821, header, owner + 'link_empty_buckets', 'cpu')
    plan.before(0x12ed70, 0x520002eb, header, owner + 'visit_empty_buckets', 'cpu')
    header, owner = 'at1_screen_record_source.hpp', 'ps2::screen_record_source::'
    for pc in (0x1104e8, 0x111b00, 0x123068, 0x123408):
        plan.before(pc, instruction(image, pc), header, owner + 'authenticate')
    plan.replace(0x1104e8, 0x11074c, instruction(image, 0x1104e8), header, owner + 'colored_strip', 'cpu')
    plan.skip(0x111b14, 0x111b2c, instruction(image, 0x111b14), 0x111b2c)
    plan.before(0x111b2c, instruction(image, 0x111b2c), header, owner + 'captured_strip',
                'cpu', result='jump_true:00111BEC')
    for first, last, method, args, budget in (
            (0x111bec, 0x111d18, 'textured_strip', ('cpu',), 56),
            (0x1230b8, 0x123170, 'panel', ('cpu',), 41),
            (0x123430, 0x1234b8, 'begin_points', ('cpu',), 31),
            (0x1234c4, 0x12351c, 'point', ('cpu', 'word:17', 'word:11'), 22)):
        plan.replace(first, last, instruction(image, first), header, owner + method, *args,
                     result=f'jump:{last:08X}', budget=budget)
    for pc in (0x111bc0, 0x111bdc, 0x111be8):
        plan.discard(pc, instruction(image, pc))


def callback_rectangle(plan, image):
    header, owner = 'at1_callback_screen_source.hpp', 'ps2::callback_screen_source::'
    plan.before(0x110080, instruction(image, 0x110080), header, owner + 'authenticate')
    plan.skip(0x110094, 0x1100ac, instruction(image, 0x110094), 0x1100ac, budget=6)
    plan.before(0x1100b0, instruction(image, 0x1100b0), 'at1_screen_texture_source.hpp',
                'ps2::screen_source::surface_index', 'word:5', result='jump_true:0011013C')
    plan.replace(0x11013c, 0x1102e0, instruction(image, 0x11013c), header, owner + 'rectangle',
                 'cpu', result='jump:001102E0', budget=100)
    for pc in (0x110110, 0x11012c, 0x110138):
        plan.discard(pc, instruction(image, pc))


# Only calls retained by live authors: retired author ranges have no image
# readiness query. Raw C++ text is not the source of the resource decision.
TEXTURE_TOUCH_SITES = tuple(sorted((pc, offset) for offset, sites in (
    (60, (
        0x113f84, 0x1145e8, 0x114888, 0x114b2c, 0x114d74, 0x115104, 0x1154ec,
        0x115ad8, 0x119f9c, 0x120428, 0x120618, 0x1208a4, 0x120b64, 0x126704,
        0x126a30, 0x127e7c, 0x128180, 0x128534, 0x12cef4, 0x135e58, 0x136018,
        0x1625fc, 0x16bdac, 0x181b24, 0x181c10, 0x181e1c, 0x181f44, 0x1ccc98,
        0x1ccd88, 0x2f2e70, 0x306828, 0x306c40,
    )),
    (64, (
        0x1100d4, 0x111898, 0x111b84, 0x11213c, 0x1122e4, 0x156c04, 0x157230,
        0x16951c,
    )),
) for pc in sites))
TEXTURE_EVICTION_RANGE = (0x10d804, 0x10dd30)


def texture_readiness(plan, image):
    header = 'at1_texture_manager.hpp'
    owner = 'ps2::at1_texture_manager::'
    plan.retire(*TEXTURE_EVICTION_RANGE, retired='trap')
    for pc, palette_offset in TEXTURE_TOUCH_SITES:
        plan.discard(pc - 16, 0x8dcf0000)
        plan.branch(pc - 12, 0x05e00006, header, owner + 'image_ready', 'word:14', invert=True)
        for offset, expected in ((0, 0x0c043655), (4, 0x95c5001a), (8, 0x10000004)):
            if instruction(image, pc + offset) != expected:
                raise ValueError(f'texture residency source changed: {pc:08X}')
        delay = instruction(image, pc + 12)
        if delay == 0x8fa400f0:  # Reload the original author from the stack.
            method, args = 'resume_image_from_stack', ('cpu',)
        elif delay & ~(31 << 21) == 0x202d:  # daddu a0, rs, zero
            method, args = 'resume_image_author', ('cpu', f'doubleword:{(delay >> 21) & 31}')
        else:
            raise ValueError(f'texture residency delay slot changed: {pc:08X}')
        plan.replace(pc - 4, pc + 16, 0x95c40000, header, owner + method, *args,
                     result=f'jump:{pc+28:08X}', budget=5)
        palette = pc + palette_offset
        plan.discard(palette, 0x8daf0004)
        plan.branch(palette + 4, instruction(image, palette + 4),
                    header, owner + 'palette_ready', 'word:13', invert=True)


def capture_surfaces(plan, image):
    header, owner = 'at1_capture_source.hpp', 'ps2::at1_capture_source::'
    for first, last, method in (
            (0x182cb8, 0x182ce8, 'initialize'), (0x182ce8, 0x182e10, 'allocate'),
            (0x182e10, 0x182e68, 'retire'), (0x182e68, 0x182ff0, 'begin'),
            (0x182ff0, 0x183100, 'restore'), (0x183100, 0x183224, 'capture')):
        plan.replace(first, last, instruction(image, first), header, owner + method, 'cpu')
    plan.before(0x183754, instruction(image, 0x183754), header, owner + 'select', 'word:18')
    for pc, register in ((0x3061f4, 16), (0x306698, 21)):
        plan.instruction(pc, 0x940f002c | register << 21, header,
                         owner + 'curve_capture_live', f'word:{register}', result='word:15')
    for entry, first, last, again, projected in (
            (0x306804, 0x30688c, 0x306bbc, 0x3067d0, 1),
            (0x306c1c, 0x306ca4, 0x306ee0, 0x306be0, 0)):
        plan.before(entry, 0x240f0140, header, owner + 'prepare_capture_bank', 'cpu',
                    result=f'jump_true:{first:08X}')
        plan.replace(first, last, instruction(image, first), header, owner + 'fan_continuation',
                     'cpu', f'constant:{projected:X}', f'constant:{again:X}', 'constant:306EE0',
                     result=f'select:{again:08X},00306EE0')


def screen(plan, image):
    materials(plan, image)
    font(plan, image)
    surface_geometry(plan, image)
    cadence(plan, image)
    boot(plan, image)
    retire_graphics(plan, image)
    texture_lifetime(plan, image)
    texture_construction(plan, image)
    callback_lines(plan, image)
    callback_rectangle(plan, image)
    screen_records(plan, image)
    capture_surfaces(plan, image)
    texture_readiness(plan, image)
