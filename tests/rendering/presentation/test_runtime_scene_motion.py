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


@pytest.mark.parametrize('mode', (0, 1, 2))
@pytest.mark.parametrize('case', presentation.VISUAL_RUNTIME_CASES)
def test_current_world_at_absolute_game_time(visual_presenter: Path, mode: int, case: str):
    result = presentation.run_presentation_case(visual_presenter, mode, case)
    assert result.returncode == 0, result.stdout + result.stderr
    assert f'visual presentation {case}: PASS' in result.stdout


@pytest.mark.parametrize('mode', (0, 1, 2))
@pytest.mark.parametrize('depth', (2, 4))
def test_target_lifetime_uses_the_ordinary_queue_budget(visual_presenter: Path, mode: int, depth: int):
    result = presentation.run_presentation_case(visual_presenter, mode, 'resources', depth=depth)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'visual presentation resources: PASS' in result.stdout
