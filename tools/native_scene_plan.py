"""Bind scene membership, simulation and presentation to decoded source operands."""
from native_service_plan import instruction


def scene_observers(plan, image):
    for pc in (0x1a1fa8, 0x1a271c, 0x1a2c98, 0x1a3024, 0x1a350c):
        plan.before(pc, instruction(image, pc), 'at1_field_camera.hpp',
                    'ps2::field_camera::publish_source', 'cpu', 'pc')
    for pc, method, argument in ((0x1a2964, 'cut_yaw', 'cpu'),
                                 (0x1a3134, 'cut', 'word:4'),
                                 (0x342308, 'publish_look_at', 'cpu')):
        plan.before(pc, instruction(image, pc), 'at1_field_camera.hpp',
                    'ps2::field_camera::' + method, argument)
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


def scene(plan, image):
    scene_observers(plan, image)
    scene_registry(plan, image)
