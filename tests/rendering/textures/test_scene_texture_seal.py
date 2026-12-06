"""Production native source retention, including real Vulkan resource lifetime."""
import os
from pathlib import Path
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[3]


def test_immutable_scene_texture(tmp_path):
    if not os.environ.get('AT1_LINUX_VULKAN_ROOT'):
        pytest.skip('set AT1_LINUX_VULKAN_ROOT for the pinned native Vulkan SDK')
    result = subprocess.run([sys.executable, ROOT/'tests/run_scene_texture_seal_vulkan.py'],
                            env={**os.environ, 'AGENT_OBJ_DIR': str(tmp_path)},
                            text=True, capture_output=True, timeout=300)
    # The runner checks all fixture exits and rejects unexpected Vulkan validation
    # errors. The fixture itself checks pixels, depth behavior and draw order.
    assert result.returncode == 0, result.stdout + result.stderr
