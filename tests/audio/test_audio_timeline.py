"""Saved and rejected machine states preserve the correct device PCM timeline."""
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tests/runtime'))
from test_ee_hotload import build_state_fixture


def test_audio_timeline(tmp_path):
    exe = tmp_path / 'audio-timeline'
    native = ROOT / 'native'
    sources = [Path(__file__).with_name('audio_timeline_cpu.cpp'), ROOT / 'upstream/runtime/core/host/stretch.cpp',
               *(native / name for name in ('at1_native_resources.cpp', 'at1_resource_package.cpp',
                   'at1_resource_file.cpp', 'at1_native_lzr.cpp', 'at1_native_strings.cpp'))]
    env = build_state_fixture(exe, sources, with_spu2=True, sanitize=True)
    subprocess.run([exe, tmp_path / 'timeline.state'], env=env, check=True, timeout=60)
