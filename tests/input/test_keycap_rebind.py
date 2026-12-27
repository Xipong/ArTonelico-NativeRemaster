"""Rebind real SDL scancodes and consume the native menu/title prompt."""
from native_fixture_build import NativeProgram, SANITIZERS, SECTIONS, run_native


def test_rebound_keycap_publication(tmp_path):
    host = 'upstream/runtime/host'
    program = NativeProgram(
        ('tests/input/keycap_rebind.cpp', host + '/keymap.cpp', 'native/at1_input_prompts.cpp'),
        (host, 'native', 'upstream/runtime/runtime/include'),
        ('-O1', *SECTIONS, *SANITIZERS), link=('-Wl,--gc-sections',), sdl=True)
    run_native(program.build(tmp_path / 'keycap-rebind'), expect=('0 missing glyph/title publications',))
