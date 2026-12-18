"""Shared opt-in retail AOT fixtures (no setup unless requested)."""
import os
from pathlib import Path

import pytest

from portable_aot_inputs import desktop_text_inputs, raw_aot, wide_stage
from system_sprite_fixture import system_sprite_player


@pytest.fixture
def linux_vulkan_sdk():
    root = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    if not root:
        pytest.skip('set AT1_LINUX_VULKAN_ROOT to the Vulkan fixture SDK')
    return Path(root).resolve()


@pytest.fixture(scope="session")
def desktop_kernel(tmp_path_factory):
    """Reuse the same instrumented coordinator in isolated selector processes."""
    from functools import cache
    from items_kernel_sources import desktop_objects, run_items_kernel

    @cache
    def owners(optimization, sanitize):
        return desktop_objects(tmp_path_factory.mktemp('desktop-owners'), optimization, sanitize)

    def run(source, elf, *, extra=(), case_args=((),), optimized=False, flags=()):
        optimization = '-O1' if optimized else '-O0'
        sanitize = not optimized or os.environ.get('AT1_SYSTEM_MENU_SANITIZE') == '1'
        run_items_kernel(source, elf, owners=extra, link=owners(optimization, sanitize),
                         optimization=optimization, sanitize=sanitize, flags=flags, case_args=case_args)

    return run
