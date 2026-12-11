"""Drive actual Items selectors from published rows and target cards."""
from functools import cache

import pytest

from items_kernel_sources import run_items_selector, target_objects
from items_target_cases import run_target


@pytest.fixture(scope="module")
def target_owners(tmp_path_factory):
    # Building is lazy so source-only runs skip before compiling any owners.
    @cache
    def get():
        return target_objects(tmp_path_factory.mktemp('target-owners'))

    return get


@pytest.mark.parametrize('name', ['category', 'confirmation'])
def test_kernel_selector(raw_aot, name):
    run_items_selector(name)


@pytest.mark.parametrize('all_party', [False, True], ids=['actor', 'party'])
def test_target(raw_aot, all_party, target_owners):
    run_target(target_owners(), all_party=all_party, widescreen=False)


@pytest.mark.parametrize('all_party', [False, True], ids=['actor', 'party'])
def test_wide_target(raw_aot, wide_stage, all_party, target_owners):
    run_target(target_owners(), all_party=all_party, widescreen=True)
