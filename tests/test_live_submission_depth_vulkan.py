"""Read back ordered Vulkan transfers while reusing their upload source."""
from pathlib import Path
import subprocess

from vulkan_fixture import build_linux_fixture, linux_run_env


def test_submitted_frames_preserve_their_payload(tmp_path, linux_vulkan_sdk):
    binary = build_linux_fixture(
        tmp_path / 'live-depth', linux_vulkan_sdk,
        [Path(__file__).with_name('live_submission_depth_vulkan.cpp')],
        flags=('-Wall', '-Wextra', '-Werror'), timeout=60)
    subprocess.run([binary], check=True, timeout=30,
                   env=linux_run_env(tmp_path / 'runtime', tmp_path / 'cache'))
