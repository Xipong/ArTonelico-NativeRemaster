"""Bind scene membership, simulation and presentation to decoded source operands."""
from aot_stage import retail_instruction as instruction


def scene_observers(plan, image):
    for pc in (0x1a1fa8, 0x1a271c, 0x1a2c98, 0x1a3024, 0x1a350c):
        plan.before(pc, instruction(image, pc), 'at1_field_camera.hpp',
                    'ps2::field_camera::publish_source', 'cpu', 'pc')
    for pc, method, argument in ((0x1a2964, 'cut_yaw', 'cpu'),
                                 (0x1a3134, 'cut', 'word:4'),
                                 (0x342308, 'publish_look_at', 'cpu')):
        plan.before(pc, instruction(image, pc), 'at1_field_camera.hpp',
                    'ps2::field_camera::' + method, argument)
    plan.before(0x151bdc, 0xdfb00000, 'at1_field_camera.hpp',
                'ps2::field_camera::publish_map_model_camera', 'cpu')
    # Invalidate the previous map's owner before the retail slot is cleared.
    plan.before(0x2cef9c, instruction(image, 0x2cef9c), 'at1_field_camera.hpp',
                'ps2::field_camera::cut_map_model_camera')
    header, owner = 'at1_scene_capture.hpp', 'ps2::at1_scene_capture::actor_scene::'
    for pc, method, result in (
            (0x127ca4, 'publish_warm_pose', 'jump_true:00128740'),
            (0x127ca4, 'prepare', 'jump_true:00127E40'),
            (0x127ee0, 'submit_active', 'jump_true:00128728'),
            (0x127efc, 'submit_active', 'jump_true:00128728'),
            (0x128728, 'finish_part', 'continue'),
            (0x1b43ec, 'simulation_updated', 'continue')):
        plan.before(pc, instruction(image, pc), header, owner + method, 'cpu', result=result)
    for header, method, args in (
        ('at1_room_objects_source.hpp', 'ps2::at1_room_objects_source::retire_allocation', ('word:16',)),
        ('at1_scene_lists.hpp', 'ps2::at1_scene_lists::stage_environment::retire_allocation', ('word:16',)),
        ('at1_geometry.hpp', 'ps2::at1_geometry::world_allocation_freed', ('word:16', 'source_ram')),
    ):
        plan.before(0x3dbf5c, instruction(image, 0x3dbf5c), header, method, *args)
    # Ten decoded instructions precede the old 23-cycle submission and four
    # remain in the material tail. Keep the full 18-cycle direct continuation.
    plan.skip(0x131138, 0x131180, instruction(image, 0x131138), 0x131180, budget=13)
    plan.replace(0x131180, 0x1311b8, instruction(image, 0x131180), 'at1_scene_fade.hpp',
                 'ps2::screen_fade::publish', 'cpu', result='jump:001311B8', budget=14)


def scene_registry(plan, image):
    header, owner = 'at1_scene_registry.hpp', 'ps2::at1_scene_registry::'

    def reads(first, last, source, count):
        found = []
        for pc in range(first, last, 4):
            word = instruction(image, pc)
            if word >> 26 == 35 and (word >> 21) & 31 == source and word & 65535 == 0:
                found.append(pc)
                plan.instruction(pc, word, header, owner + 'source_actor', f'word:{source}',
                                 result=f'word:{(word >> 16) & 31}')
        if len(found) != count:
            raise ValueError(f'actor registry load operands changed at {first:#x}')

    def skip(pc, register, cost, free=False):
        plan.before(pc, instruction(image, pc), header, owner + 'skip_slots',
                    'cpu', f'constant:{register:X}', f'constant:{cost:X}', 'pc',
                    f'constant:{int(free)}', result='return_true')

    plan.replace(0x1aed60, 0x1aed7c, instruction(image, 0x1aed60), header,
                 owner + 'initialize_continuation', 'cpu', result='select:001AED7C')
    plan.replace(0x1aee1c, 0x1aee28, instruction(image, 0x1aee1c), header,
                 owner + 'publish_player', 'cpu')
    plan.retire(0x1af0a8, 0x1af104)
    for first, last, key in ((0x1af104, 0x1af14c, 8), (0x1af14c, 0x1af194, 186)):
        plan.retire(first, last)
        for pc, resumed in ((first, False), (first + 16, True)):
            plan.entry(pc, instruction(image, pc), header, owner + 'query', 'cpu',
                       f'constant:{key:X}', f'constant:{first + 16:X}', f'constant:{int(resumed)}')
    for first, last, address, count in (
            (0x1ab4b0, 0x1ab564, 15, 1), (0x1aee38, 0x1aee6c, 14, 1),
            (0x1aee88, 0x1aeedc, 16, 2), (0x1aef08, 0x1aef68, 16, 2),
            (0x1af194, 0x1af234, 14, 1), (0x1af194, 0x1af234, 16, 5)):
        reads(first, last, address, count)
    for pc, register, cost, free in (
            (0x1ab4b0, 16, 7, False), (0x1aee38, 13, 9, True),
            (0x1aee88, 14, 9, False), (0x1aef08, 14, 7, True),
            (0x1af2a4, 16, 21, False)):
        skip(pc, register, cost, free)
    for first, last, address, value, count in (
            (0x1aee38, 0x1aee6c, 14, 4, 1), (0x1aee88, 0x1aeedc, 16, 0, 1),
            (0x1aef08, 0x1aef68, 16, 2, 1), (0x1af194, 0x1af234, 16, 0, 2)):
        word = (43 << 26) | (address << 21) | (value << 16)
        sites = [pc for pc in range(first, last, 4) if instruction(image, pc) == word]
        if len(sites) != count:
            raise ValueError(f'actor registry store operands changed at {first:#x}')
        for pc in sites:
            plan.instruction(pc, word, header, owner + 'source_register', f'word:{address}', f'word:{value}')
    for first, last, cursor, address, count in (
            (0x1af250, 0x1af294, 4, 15, 1), (0x1af2e8, 0x1af328, 16, 15, 1),
            (0x1af348, 0x1af380, 16, 15, 1), (0x1af3ac, 0x1af3ec, 16, 15, 1),
            (0x1af40c, 0x1af444, 16, 15, 1), (0x1af478, 0x1af514, 17, 16, 2),
            (0x1af524, 0x1af59c, 17, 16, 2), (0x1af5d8, 0x1af650, 17, 16, 2),
            (0x1af804, 0x1af884, 17, 16, 2), (0x1af8d0, 0x1af94c, 17, 16, 2),
            (0x1af978, 0x1af9e8, 17, 16, 2), (0x1afa08, 0x1afa44, 16, 15, 1),
            (0x1afa80, 0x1afae0, 17, 16, 2), (0x1afb00, 0x1afb4c, 16, 15, 1),
            (0x1afb6c, 0x1afba8, 16, 15, 1)):
        reads(first, last, address, count)
        skip(first, cursor, 7)
    plan.replace(0x1c7934, 0x1c7c48, instruction(image, 0x1c7934), 'at1_field_interaction.hpp',
                 'ps2::at1_field_interaction::confirm', 'cpu', retired='remove')
    plan.retire(0x1c7fb0, 0x1c7fd0)


def qmap(plan, image):
    header, owner = 'at1_qmap_atlas.hpp', 'ps2::at1_qmap_atlas::'
    for kind, first, end in ((0, 0x15c000, 0x15c33c), (1, 0x15c33c, 0x15cad0),
                             (2, 0x15cad0, 0x15d184), (4, 0x15d184, 0x15d848),
                             (3, 0x15d848, 0x15e034)):
        plan.own(first, end, instruction(image, first), header,
                 owner + f'render_world<{kind}>', 'cpu', 'pc', 'depth')
    plan.replace(0x15f428, 0x15f4ec, instruction(image, 0x15f428), header,
                 owner + 'prepare_field_record_basis<false>', 'cpu', result='jump:0015F4EC')
    plan.replace(0x15f5c4, 0x15f63c, instruction(image, 0x15f5c4), header,
                 owner + 'test_local_list_bounds', 'cpu')
    plan.retire(0x15f63c, 0x15f730)
    for pc in (0x15f63c, 0x15f6dc, 0x15f6f0, 0x15f704, 0x15f710):
        plan.entry(pc, instruction(image, pc), header, owner + 'route_local_list',
                   'cpu', 'pc', 'depth', 'call:0015F730:0015F704')
    # The item roster, live jump table, callbacks and restore are regular EE
    # control. Only a compiled room placement can elide material callbacks.
    for pc, method, target in ((0x15f744, 'begin_item', 0x15f764), (0x15f7f0, 'finish_item', 0x15f830)):
        plan.before(pc, instruction(image, pc), header, owner + method, 'cpu', result=f'jump_true:{target:08X}')
    # R14's descriptor belongs to the fallback path at the shared suffix.
    for pc in (0x15f770, 0x15f7a0, 0x15f7b4, 0x15f7c8, 0x15f7dc, 0x15f7ec):
        plan.discard(pc, 0x8e0e0000)

    plan.before(0x1b0088, instruction(image, 0x1b0088), header, owner + 'field_registry_projection.begin', 'cpu')
    plan.retire(0x1b0090, 0x1b00c4)
    for pc, begin in ((0x1b0090, 'true'), (0x1b0094, 'false')):
        plan.entry(pc, instruction(image, pc), header, owner + f'field_member<{begin}>', 'cpu',
                   result='select:001B02FC,001B02EC,001B00C4')
    for pc in (0x1b00d4, 0x1b00dc, 0x1b00ec, 0x1b0194, 0x1b01c8, 0x1b01dc):
        plan.scope(pc, instruction(image, pc), header, owner + 'field_call')
    plan.scope(0x1b00fc, instruction(image, 0x1b00fc), header, owner + 'project_field', 'cpu', 'depth')
    plan.replace(0x1b0138, 0x1b0194, instruction(image, 0x1b0138), header, owner + 'field_bounds',
                 'cpu', result='select:001B01A4,001B0194', retired='remove')
    plan.before(0x1b0194, instruction(image, 0x1b0194), header, owner + 'finish_qmap_run')
    for pc in (0x1b01ec, 0x1b02dc):
        plan.instruction(pc, 0x8e0f0000, header, owner + 'field_room_has_placement', 'cpu', result='word:15')
    plan.replace(0x1b0218, 0x1b02d8, instruction(image, 0x1b0218), header, owner + 'route_field_scene_item',
                 'cpu', 'depth', 'call:0015F730:001B02D8', result='select:001B02D8')
    for pc in (0x1b02e0, 0x1b02f0):
        plan.scope(pc, instruction(image, pc), header, owner + 'field_preempt')
    plan.before(0x1b02fc, instruction(image, 0x1b02fc), header, owner + 'finish_field')


def scene(plan, image):
    scene_observers(plan, image)
    scene_registry(plan, image)
    qmap(plan, image)
