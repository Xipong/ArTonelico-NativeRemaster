"""One current visual scene at arbitrary display times, independent of EE ticks."""
from pathlib import Path
import pytest
import test_gpu_present_ack as presentation


@pytest.fixture(scope='module')
def visual_presenter(tmp_path_factory):
    out = tmp_path_factory.mktemp('visual-runtime')
    source = (presentation.RUNTIME / 'runtime/src/render/gpu/gpu.cpp').read_text()
    return presentation.compile_presentation_fixture(presentation.presentation_scopes(source), out,
                                                     'visual-runtime')


@pytest.mark.parametrize('case', presentation.VISUAL_RUNTIME_CASES)
def test_current_world_at_absolute_game_time(visual_presenter: Path, case: str):
    result = presentation.run_presentation_case(visual_presenter, case)
    assert result.returncode == 0, result.stdout + result.stderr
    assert f'visual presentation {case}: PASS' in result.stdout
