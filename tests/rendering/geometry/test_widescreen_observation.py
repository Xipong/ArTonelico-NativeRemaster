"""Exercise widescreen observations with the production binding and original ELF."""
from pathlib import Path
import os
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[3]


def test_binding_and_projection_observations_never_mutate_source(tmp_path):
    binary = tmp_path / 'widescreen-observation'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', '-O1',
        '-Wall', '-Wextra', '-Werror', '-ffunction-sections', '-fdata-sections',
        '-I', ROOT / 'native', '-I', ROOT / 'upstream/runtime/runtime/include',
        '-I', ROOT / 'upstream/runtime/engine/include',
        ROOT / 'native/at1_widescreen.cpp', Path(__file__).with_name('widescreen_observation_cpu.cpp'),
        '-Wl,--gc-sections', '-o', binary,
    ], check=True, timeout=120)
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    subprocess.run([binary, elf], check=True, timeout=30)
