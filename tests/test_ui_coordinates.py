"""Unified logical geometry, real packet boundaries and hostile viewport inputs."""
from pathlib import Path
import os
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def test_ui_coordinates(tmp_path):
    executable = tmp_path / 'ui-coordinates'
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O1', '-g',
               '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
               '-fno-sanitize-recover=all', '-no-pie', '-I'+str(ROOT/'native'),
               '-I'+str(ROOT/'upstream/runtime/runtime/include'),
               str(ROOT/'tests/ui_coordinates_cpu.cpp'), '-o', str(executable)]
    subprocess.run(command, check=True, timeout=90)
    subprocess.run([str(executable)], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))


def test_ui_coordinates_delivery():
    sys.path.insert(0, str(ROOT/'tools'))
    import build_windows as build
    import package_port as package
    import instrument_widescreen_units as wide
    import input_source_profiles as profiles
    name = 'native/at1_ui_coordinates.hpp'
    assert (ROOT/name).read_bytes() == (ROOT/'upstream/runtime/runtime/include/at1_ui_coordinates.hpp').read_bytes()
    assert name in profiles.EVD_SOURCES and name in wide.ADAPTER_SOURCES
    assert build.SYSTEM_NATIVE_SOURCES[name] == 'runtime/include/at1_ui_coordinates.hpp'
    assert build.TEXTURE_LABEL_NATIVE_SOURCES[name] == 'runtime/include/at1_ui_coordinates.hpp'
    assert 'at1_ui_coordinates.hpp' in package.SYSTEM_UI_FILES


def test_geometry_consumers_compile():
    for name in ('at1_pointer', 'at1_crafting_pointer', 'at1_dialogue_pointer',
                 'at1_battle_pointer', 'at1_items_pointer', 'at1_recipe_pointer',
                 'at1_shop_pointer', 'at1_items_categories', 'at1_items_confirmation',
                 'at1_items_target', 'at1_widescreen', 'at1_system_menu', 'at1_desktop_pointer'):
        subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-fsyntax-only',
                        '-I'+str(ROOT/'native'), '-I'+str(ROOT/'upstream/runtime/host'),
                        '-I'+str(ROOT/'upstream/runtime/runtime/include'),
                        str(ROOT/'native'/f'{name}.cpp')], check=True, timeout=60)
