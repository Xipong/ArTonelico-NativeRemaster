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
