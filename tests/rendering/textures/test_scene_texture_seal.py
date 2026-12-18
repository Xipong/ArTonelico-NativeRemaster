"""Production native source retention, including real Vulkan resource lifetime."""
import sys

from native_fixture_build import ROOT, run_native


def test_immutable_scene_texture(tmp_path, linux_vulkan_sdk):
    run_native(sys.executable, ROOT / 'tests/run_scene_texture_seal_vulkan.py',
               environment={'AGENT_OBJ_DIR': str(tmp_path)}, timeout=300)
