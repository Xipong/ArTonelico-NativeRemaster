"""Unified logical geometry, real packet boundaries and hostile viewport inputs."""
from pathlib import Path
import os
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]


def test_ui_coordinates(tmp_path):
    executable = tmp_path / 'ui-coordinates'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
               '-fno-sanitize-recover=all', '-no-pie', '-I'+str(ROOT/'native'),
               '-I'+str(ROOT/'upstream/runtime/runtime/include'),
               str(ROOT/'tests/ui/ui_coordinates_cpu.cpp'), '-o', str(executable)]
    subprocess.run(command, check=True, timeout=90)
    subprocess.run([str(executable)], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))




def test_geometry_consumers_compile():
    for name in ('at1_pointer', 'at1_crafting_pointer', 'at1_dialogue_pointer',
                 'at1_battle_pointer', 'at1_items_pointer', 'at1_recipe_pointer',
                 'at1_shop_pointer', 'at1_items_categories', 'at1_items_confirmation',
                 'at1_items_target', 'at1_widescreen', 'at1_system_menu', 'at1_desktop_pointer'):
        subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-fsyntax-only',
                        '-I'+str(ROOT/'native'), '-I'+str(ROOT/'upstream/runtime/host'),
                        '-I'+str(ROOT/'upstream/runtime/runtime/include'),
                        str(ROOT/'native'/f'{name}.cpp')], check=True, timeout=60)
