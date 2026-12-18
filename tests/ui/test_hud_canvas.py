"""Pure original-HUD geometry, material conversion and atomic renderer admission."""
from ui_component import ASAN, CORE, component, run_native

canvas = component('hud_canvas', includes=(*CORE, 'upstream/runtime/runtime/src')).fixture()


def test_hud_canvas_cpu(canvas):
    run_native(canvas, environment=ASAN)


def test_hud_unchanged_source_integration(canvas):
    run_native(canvas, 'source-integration', environment=ASAN)
