"""Native HD sprite and resident outline pixels under GPU residency pressure."""
import sys

from native_fixture_build import ROOT, run_native


def test_resident_material_pixels(tmp_path, linux_vulkan_sdk):
    runner = ROOT / 'tests/rendering/presentation/run_native_motion_prefix_vulkan.py'
    result = run_native(sys.executable, runner, 'resident-materials',
                        environment={'AGENT_OBJ_DIR': str(tmp_path)}, timeout=360)
    marker = 'PASS resident materials: exact HD and outline pixels across eviction and two submissions'
    assert marker in result.stdout.splitlines(), result.stdout + result.stderr
