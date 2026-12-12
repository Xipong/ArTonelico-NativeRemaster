"""Drive actual Items selectors from published rows and target cards."""
import pytest

from items_kernel_sources import run_items_selector
from items_target_cases import run_target


@pytest.mark.parametrize('name', ['category', 'confirmation'])
def test_kernel_selector(raw_aot, name, desktop_kernel):
    run_items_selector(name, desktop_kernel)


@pytest.mark.parametrize('all_party', [False, True], ids=['actor', 'party'])
def test_target(raw_aot, all_party, desktop_kernel):
    run_target(desktop_kernel, all_party=all_party, widescreen=False)


@pytest.mark.parametrize('all_party', [False, True], ids=['actor', 'party'])
def test_wide_target(raw_aot, wide_stage, all_party, desktop_kernel):
    run_target(desktop_kernel, all_party=all_party, widescreen=True)
