"""Native scene owners and presentation observations at decoded retail PCs."""
from aot_stage import retail_elf_binding
from native_service_plan import instruction


def widescreen(plan, image, *, stages):
    def call(event, pc, method, *args, **options):
        getattr(plan, event)(pc, instruction(image, pc), 'at1_widescreen.hpp',
                            'ps2::at1_widescreen::session().' + method, *args, **options)

    call('after', 0x3424bc, 'observe_projection_3d', 'cpu')
    call('after', 0x1a251c, 'observe_projection_2d', 'cpu')
    for pc in (0x127e40, 0x128144, 0x1284f8):
        call('branch', pc, 'native_sprite_visible', 'cpu', 'pc', invert=True)
    for pc, method in ((0x1251c0, 'begin_portrait'), (0x125604, 'finish_portrait'),
                       (0x1cae58, 'finish_prepared_encounter')):
        call('before', pc, method, 'cpu')
    for pc, method in ((0x1cf408, 'begin_burst_fills'), (0x1cf414, 'end_burst_fills'),
                       (0x1cf48c, 'begin_party_cards'), (0x1cf4a0, 'end_party_cards')):
        plan.before(pc, instruction(image, pc), 'at1_battle_hud.hpp',
                    'ps2::at1_battle_hud::' + method, 'cpu')
    call('after', 0x1cef50, 'fit_battle_camera', 'cpu')
    call('before', 0x14d554, 'movie_packet')
    call('before', 0x11660c, 'prepare_encounter_tint', 'cpu', result='jump_true:00116668')
    call('before', 0x118b58, 'prepare_encounter_type0', 'cpu', result='jump_true:00118B88')
    plan.replace(0x1165bc, 0x1165c0, instruction(image, 0x1165bc), 'at1_widescreen.hpp',
                 'ps2::at1_widescreen::session().prepare_camp_timer', 'cpu',
                 budget=1, result='jump:001165C0')

    # Native Screen and Font authors already publish the complete draw. These
    # raw packet observations exist only when testing the original producers.
    if 'screen' not in stages:
        for pc in (0x10f784, 0x10f7bc):
            call('after', pc, 'party_bar_xyz', 'cpu', 'doubleword:14')
        for pc in (0x1146ec, 0x11471c):
            call('after', pc, 'category_arrow_xyz', 'cpu', 'doubleword:15')
        for pc in (0x1149ac, 0x114a00, 0x114e98, 0x114f14):
            call('after', pc, 'party_panel_xyz', 'cpu', 'word:17', 'doubleword:14')
        for pc in (0x115c58, 0x115c8c):
            call('after', pc, 'party_panel_xyz', 'cpu', 'word:16', 'doubleword:14')
        for pc, register in ((0x11a110, 14), (0x11a1b0, 17)):
            call('after', pc, 'party_number_xyz', 'cpu', f'doubleword:{register}')
        for pc in (0x131e28, 0x131ed8):
            call('after', pc, 'text_xyz', 'doubleword:14')
        for pc, register in ((0x120590, 15), (0x1205c0, 14), (0x1209c8, 17), (0x1209d0, 16)):
            call('after', pc, 'party_panel_xyz', 'cpu', 'constant:0049D7C8', f'doubleword:{register}')
        for pc, register in ((0x120c90, 17), (0x120c98, 16)):
            call('after', pc, 'observe_tiled_panel', 'cpu', f'doubleword:{register}')
        for pc in (0x1329b4, 0x1329c8):
            call('after', pc, 'observe_text_cache_miss', 'cpu')

    for first in (0x1300b4, 0x1ddc88):
        end = first + 9 * 4
        plan.replace(first, end, instruction(image, first), 'at1_field_camera.hpp',
                     'ps2::field_camera::load_floor_basis', 'cpu', budget=9,
                     result=f'jump:{end:08X}')

    for first, end in ((0x14f4bc, 0x14f7c4), (0x14fccc, 0x14fd2c), (0x151898, 0x151a3c)):
        plan.retire(first, end, retired='trap')
    for first, end, method, family in (
        (0x14fe1c, 0x150680, 'model_pass', None),
        (0x155eb8, 0x15611c, 'render_field_direct', 'decor_strip'),
        (0x15611c, 0x156440, 'render_field_direct', 'backdrop_strip'),
        (0x157394, 0x157614, 'render_field_direct', 'decor_fan'),
        (0x157614, 0x157960, 'render_field_direct', 'backdrop_fan'),
        (0x157960, 0x157d28, 'render_field_polygon', None),
        (0x15884c, 0x158b58, 'clip_field_plane', None),
        (0x159fb4, 0x159fc4, 'init_field_record', None),
        (0x159fc4, 0x15aaa8, 'author_fields', None),
        (0x15aaa8, 0x15aaf8, 'field_list', 'decor'),
        (0x15b640, 0x15b690, 'field_list', 'backdrop'),
        (0x15b730, 0x15b780, 'field_list', 'floor'),
        (0x15b7f8, 0x15bb08, 'field_quad', None),
    ):
        args = ('cpu', 'pc', 'depth') + ((f'symbol:ps2::at1_scene_lists::{family}',) if family else ())
        plan.own(first, end, instruction(image, first), 'at1_scene_lists.hpp',
                 'ps2::at1_scene_lists::' + method, *args)

    header = 'at1_qmap_atlas.hpp'
    prefix = 'ps2::at1_qmap_atlas::'
    plan.own(0x15bcb0, 0x15c000, instruction(image, 0x15bcb0), header,
             prefix + 'render_world<0>', 'cpu', 'pc', 'depth')
    plan.replace(0x161000, 0x161078, instruction(image, 0x161000), header,
                 prefix + 'prepare_field_list_basis', 'cpu', result='jump:00161078')
    plan.entry(0x161040, instruction(image, 0x161040), header,
               prefix + 'prepare_field_list_basis', 'cpu', result='jump:00161078')
    plan.replace(0x161244, 0x16130c, instruction(image, 0x161244), header,
                 prefix + 'prepare_field_record_basis<true>', 'cpu', result='jump:0016130C')
    for first, end, target, method in (
        (0x1613c0, 0x161400, 0x161400, 'author_local_sprite'),
        (0x161400, 0x161470, 0x16180c, 'finish_local_sprite'),
        (0x161470, 0x161548, 0x16180c, 'author_local_quad'),
        (0x161548, 0x161628, 0x16180c, 'author_local_compact_plain_pair'),
        (0x161628, 0x1616c8, 0x1616c8, 'author_local_compact_pair'),
        (0x1616d0, 0x161708, 0x16180c, 'finish_local_compact_pair'),
        (0x161708, 0x16180c, 0x16180c, 'author_local_compact_quad'),
    ):
        plan.replace(first, end, instruction(image, first), header, prefix + method, 'cpu',
                     result=f'jump:{target:08X}')

    # Both original calls and delay slots remain decoder-owned. Native helpers
    # account only for their preparation; the decoder charges each call once.
    plan.replace(0x1cad50, 0x1cadac, instruction(image, 0x1cad50), 'at1_encounter_gauge.hpp',
                 'ps2::at1_encounter_gauge::prepare_tint', 'cpu', budget=2, result='jump:001CADAC')
    plan.replace(0x1cadb4, 0x1cae50, instruction(image, 0x1cadb4), 'at1_widescreen.hpp',
                 'ps2::at1_widescreen::session().prepare_encounter_fill', 'cpu', 'depth', 'symbol:ps2::kMaxDepth',
                 result='jump:001CAE50')
    words = {int(event[1], 16): int(event[2], 16) for event in plan.feature_events}
    return {'elf': retail_elf_binding(image, words), 'native_screen': 'screen' in stages}
