"""Generated HUD placement reaches real authored/packet consumers and GPU ABI."""
from functools import cache
import shutil
import sys

import pytest
from ui_component import ASAN, ROOT, RUNTIME, component, run_native

sys.path.insert(0, str(ROOT / 'tools'))
import ui_layout

# Each variant is a complete pair of placements in the authored coordinate space.
PLACEMENTS = {
    'default': (),
    'edited': (('left', -18, -12), ('center', 27, -6)),
    'offscreen': (('right', 1920, 0), ('center', 0, 1080)),
}


@pytest.fixture(scope='module')
def headers(tmp_path_factory):
    # Quoted includes resolve beside their production header. Keep one isolated
    # header set per variant, including the edited one used by both consumers.
    root = tmp_path_factory.mktemp('hud-headers')

    @cache
    def prepare(mode):
        directory = root / mode
        directory.mkdir()
        for header in (ROOT / 'native').glob('*.hpp'):
            shutil.copy2(header, directory / header.name)
        doc = ui_layout.load(ROOT / ui_layout.PROFILE)
        for name, (anchor, x, y) in zip(('field.encounter', 'dialogue.advance'), PLACEMENTS[mode]):
            doc['placements'][name].update(anchor=anchor, offset_x=x, offset_y=y)
        (directory / 'at1_ui_layout_data.hpp').write_text(ui_layout.render_header(doc), encoding='utf-8')
        return directory
    return prepare


@pytest.mark.parametrize('mode', ['default', 'edited'])
def test_edited_hud_layout_consumers(tmp_path, headers, mode):
    program = component('hud_layout', includes=(headers(mode), RUNTIME))
    args = () if mode == 'default' else ('edited',)
    run_native(program.build(tmp_path / 'layout'), *args, environment=ASAN, expect=('HUD_LAYOUT PASS',))


@pytest.mark.parametrize('mode', ['edited', 'offscreen'])
def test_edited_artwork_and_caption_render_consumers(tmp_path, headers, mode):
    from test_native_hud_gpu import build_cpu_hud

    binary = tmp_path / 'render-consumers'
    build_cpu_hud(ROOT, binary, headers(mode))
    run_native(binary, mode + '-layout', environment=ASAN, timeout=90,
               expect=(f'NATIVE_HUD_{mode.upper()}_LAYOUT PASS',))
