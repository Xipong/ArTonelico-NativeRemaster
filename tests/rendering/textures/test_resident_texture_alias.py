"""Native HD sprite and resident outline pixels under GPU residency pressure."""
import os
from pathlib import Path
import subprocess
import sys

import pytest


ROOT = Path(__file__).resolve().parents[3]


def test_resident_material_pixels(tmp_path):
    if not os.environ.get('AT1_LINUX_VULKAN_ROOT'):
        pytest.skip('set AT1_LINUX_VULKAN_ROOT for the pinned native Vulkan readback')
    runner = ROOT / 'tests/rendering/presentation/run_native_motion_prefix_vulkan.py'
    result = subprocess.run([sys.executable, runner, 'resident-materials'],
                            env={**os.environ, 'AGENT_OBJ_DIR': str(tmp_path)},
                            text=True, capture_output=True, timeout=360)
    assert result.returncode == 0, result.stdout + result.stderr
    assert 'PASS resident materials: exact HD and outline pixels across eviction and two submissions' in result.stdout.splitlines(), result.stdout + result.stderr
