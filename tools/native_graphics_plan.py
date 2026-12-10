"""Native renderer ownership at decoded retail source instructions."""
from aot_stage import ELF_VMA_BIAS
from native_service_plan import instruction


# Source authors whose values define the display resource lifetime. The texture
# descriptor has its own resident witness; the remaining ranges bind publish.
DISPLAY_SCOPES = (
    ('unit_0003.cpp', 0x10d1ec, 0x10d3b4),
    ('unit_0001.cpp', 0x106320, 0x10694c),
    ('unit_0020.cpp', 0x183cfc, 0x183d30),
    ('unit_008F.cpp', 0x33cff0, 0x33d190),
    ('unit_008F.cpp', 0x33d2a8, 0x33d9d0),
    ('unit_008F.cpp', 0x33ec78, 0x33f350),
)
DISPLAY_BINDINGS = 'at1_display_bindings.hpp'


def display_bindings(image):
    rows = ['#pragma once', '#include "at1_display_source.hpp"',
            'namespace ps2::display_binding {']
    for index, (_, first, last) in enumerate(DISPLAY_SCOPES[1:]):
        data = image[first - ELF_VMA_BIAS:last - ELF_VMA_BIAS]
        rows.append(f'inline constexpr std::uint8_t code_{index}[]={{' + ','.join(map(str, data)) + '};')
    rows += ['inline constexpr at1_display_source::Guard guards[]{']
    rows += [f'{{0x{first:x}u,code_{index}}},'
             for index, (_, first, _) in enumerate(DISPLAY_SCOPES[1:])]
    rows += ['};', 'inline constexpr at1_display_source::Binding binding{guards};', '}']
    return ('\n'.join(rows) + '\n').encode()


def display(plan, image):
    plan.assets[DISPLAY_BINDINGS] = display_bindings(image)
    plan.replace(0x33ef60, 0x33efc0, instruction(image, 0x33ef60), DISPLAY_BINDINGS,
                 'ps2::at1_display_source::publish', 'cpu', 'symbol:ps2::display_binding::binding')
    plan.before(0x10d21c, instruction(image, 0x10d21c), 'at1_display_source.hpp',
                'ps2::at1_display_source::bind_texture_descriptor', 'cpu')


def resource_graphics(plan, image):
    display(plan, image)
    hip_textures(plan, image)


def hip_textures(plan, image):
    header, owner = 'at1_hip_textures.hpp', 'ps2::hip_textures::'

    def replace(first, last, method, *args, result='return', budget=0):
        plan.replace(first, last, instruction(image, first), header, owner + method,
                     *args, result=result, budget=budget)

    def skip(first, last, target, *, budget=0):
        plan.skip(first, last, instruction(image, first), target, budget=budget)

    replace(0x14f1b0, 0x14f1f0, 'section_image_source', 'cpu', result='jump:0014F1F0', budget=1)
    replace(0x14f380, 0x14f3c0, 'section_material_source', 'cpu', result='jump:0014F3C0', budget=1)
    replace(0x3364d0, 0x336d70, 'prepare_embedded', 'cpu')
    plan.retire(0x33a1e8, 0x33afe8, retired='trap')
    plan.entry(0x33ae38, instruction(image, 0x33ae38), header, owner + 'prepare_tim2', 'cpu')
    plan.retire(0x33b2f0, 0x33b7a8, retired='trap')
    plan.entry(0x33b360, instruction(image, 0x33b360), header, owner + 'select_picture', 'cpu')

    # Keep the game's allocation/error callbacks and continuation ABI. Native
    # images have no SDK packet field at plugin+28 or a second upload owner.
    for pc, register, ready, failed in (
            (0x336e04, 17, 0x336e88, 0x336e0c),
            (0x33b088, 16, 0x33b0c4, 0x33b090),
            (0x33b144, 16, 0x33b15c, 0x33b14c)):
        replace(pc, pc + 8, 'allocation_continuation', f'doubleword:{register}',
                f'constant:{ready:X}', f'constant:{failed:X}',
                result=f'select:{ready:08X},{failed:08X}', budget=2)
    for first, last in ((0x336e1c, 0x336e88), (0x336f88, 0x337098), (0x33b0a0, 0x33b0c4)):
        plan.retire(first, last, retired='trap')
    for pc in (0x336e8c, 0x336f58, 0x33b0cc, 0x33b190):
        skip(pc, pc + 4, pc + 4, budget=1)
    skip(0x33b0e4, 0x33b0ec, 0x33b198, budget=2)
    replace(0x336e9c, 0x336ec0, 'complete_embedded_prepare', 'cpu',
            result='select:00336F68,00336F60')
    for first, last, plugin, handle, done, failed in (
            (0x336ec0, 0x336f04, 18, 17, 0x336f60, 0x336f10),
            (0x33b0ec, 0x33b140, 17, 16, 0x33b198, 0x33b14c)):
        replace(first, last, f'enqueue_plugin<{plugin},{handle}>', 'cpu',
                f'constant:{done:X}', f'constant:{failed:X}',
                result=f'select:{done:08X},{failed:08X}', budget=3)
    replace(0x336f20, 0x336f50, 'release_embedded', 'cpu', result='jump:00336F50')
    replace(0x33b15c, 0x33b178, 'release', 'cpu', 'word:16', result='jump:0033B178')
