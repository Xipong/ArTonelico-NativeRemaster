"""Native input, pointer geometry and SDL button ownership under ASan and UBSan."""
from native_fixture_build import NativeProgram, WARNINGS, SANITIZERS


def input_case(name, *flags, sdl=False, expect=(), build=30, timeout=15):
    sources = [f'tests/input/{name}.cpp']
    if sdl:
        sources.append('upstream/runtime/host/keymap.cpp')
    return NativeProgram(
        tuple(sources), includes=('native', 'upstream/runtime/host', 'upstream/runtime/runtime/include'),
        flags=('-O1', *WARNINGS, *flags, *SANITIZERS), compiler='g++', timeout=build, sdl=sdl,
    ).test(environment={'ASAN_OPTIONS': 'detect_leaks=0'}, expect=expect, timeout=timeout)


test_original_action_projection_parity = input_case(
    'native_action_state', expect=('action/projection parity 570912 cases',))
test_original_fit_mapping_parity = input_case(
    'native_input_coordinates', expect=('coordinate parity PASS 216562',))
test_pointer_spaces = input_case('pointer_spaces_cpu', '-g', expect=('pointer spaces PASS:',), build=60, timeout=30)
test_original_button_lifecycle_parity = input_case('native_button_state')
test_dialogue_click_respects_owner_and_tick = input_case('native_button_state_sdl', sdl=True, build=60)
test_pointer_presentation_retirement = input_case('pointer_presentation_retirement', '-pthread', build=90, timeout=30)
