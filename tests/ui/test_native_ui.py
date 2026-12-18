"""Bounded native PC UI component gates; requires the workspace storage wrapper."""
import json
import os
from pathlib import Path

from native_fixture_build import NativeProgram, ROOT, SECTIONS, WARNINGS, run_native

RUNTIME = ROOT / 'upstream/runtime'
INCLUDES = ('native', RUNTIME/'runtime/include', RUNTIME/'runtime/src')
PC_INCLUDES = (*INCLUDES, RUNTIME/'host')


def ui_result(name, source, includes, *args, flags=()):
    binary = Path(os.environ['AGENT_OBJ_DIR']) / name
    NativeProgram(('tests/ui/' + source,), includes, ('-O1', '-g', *WARNINGS, *flags),
                  compiler='g++', sanitize_env='AT1_UI_SANITIZE', timeout=90).build(binary)
    result = json.loads(run_native(binary, *args).stdout)
    Path(os.environ['AGENT_OUT_DIR'], name + '.json').write_text(json.dumps(result) + '\n')
    return result


def test_native_ui_geometry_and_target_admission():
    ui_result('native-ui-cpu', 'native_ui_cpu.cpp', INCLUDES)


def test_native_pc_page_dense_glyph_producer():
    result = ui_result('native-pc-density', 'native_pc_density_cpu.cpp', PC_INCLUDES,
                       ROOT/'localization/ru-opening/typeface/DaysOne-Regular.ttf',
                       ROOT/'localization/pc-settings.lang', flags=(*SECTIONS, '-Wl,--gc-sections', '-pthread'))
    assert result['density'] == 2 and result['logical_width'] == 432 and result['logical_height'] == 342
    assert result['real_pc_pages'] == 160


def test_native_ui_glyph_atlas_matches_cpu_painter():
    ui_result('native-ui-atlas', 'native_ui_atlas_cpu.cpp', ('native',))


def test_delivered_pc_settings_font(tmp_path):
    import importlib.util

    spec = importlib.util.spec_from_file_location("font_profiles", ROOT / "tools/font_profiles.py")
    fonts = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(fonts)

    destination = tmp_path / 'player'
    fonts.install(ROOT, destination, fonts.admit(ROOT))
    rows = json.loads((ROOT / 'assets/fonts/profiles.json').read_bytes())
    pins = '/'.join(row['sha256'] for row in rows['profiles'])
    binary = destination / 'settings-font'
    NativeProgram(('tests/ui/pc_settings_font_cpu.cpp', 'native/at1_system_menu.cpp',
                   'native/ui/text/font.cpp', 'native/ui/text/state.cpp'),
                  PC_INCLUDES, ('-O1', *WARNINGS, *SECTIONS, '-Wl,--gc-sections',
                                f'-DAT1_PC_FONT_SHA256="{pins}"'), compiler='g++').build(binary)
    run_native(binary, destination, 'accept')
    default = next(row for row in rows['profiles'] if row['id'] == rows['default_profile'])
    face = destination / default['file']
    with face.open('r+b') as stream:
        stream.write(b'BAD!')
    run_native(binary, destination, 'reject')
    face.unlink()
    run_native(binary, destination, 'reject')
