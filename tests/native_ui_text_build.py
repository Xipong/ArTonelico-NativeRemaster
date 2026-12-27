"""Production UI text translation units for direct native fixture builds."""
from pathlib import Path


def ui_text_sources(root):
    native = Path(root) / 'native'
    return [native / 'at1_ui_text.cpp', *sorted((native / 'ui/text').glob('*.cpp'))]


def build_ui_probe(exe, mode):
    """Use one native build recipe for packaged and private UI witnesses."""
    import os
    import shutil
    from unittest import SkipTest
    from native_fixture_build import NativeProgram, ROOT, SECTIONS
    compiler = os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
    if not compiler:
        raise SkipTest('requires a C++20 compiler')
    sources = [ROOT / 'tests/native_ui_text_test.cpp', *ui_text_sources(ROOT)]
    if mode in ('CAPACITY', 'NEMO_LABELS'):
        sources.extend(('native/at1_font_raster.cpp', 'native/at1_story_controls.cpp'))
    if mode == 'CAPACITY':
        sources.append('native/at1_name_text.cpp')
    return NativeProgram(
        compiler=compiler, timeout=180, sources=tuple(sources),
        includes=('native', 'upstream/runtime/runtime/include'),
        flags=('-O1', '-w', *SECTIONS, '-DUI_TEST_' + mode), link=('-Wl,--gc-sections',),
    ).build(exe)
