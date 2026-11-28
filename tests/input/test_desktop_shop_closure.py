"""Desktop without Recipe still requires Coordinator's compiled Shop bridges."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import build_windows as build
import input_source_profiles as profiles
import instrument_pointer_units as pointer

SHOP = ('native/at1_shop_pointer.hpp', 'native/at1_shop_pointer.cpp')


def stage(tmp_path):
    sources = {}
    (tmp_path / 'CMakeLists.txt').write_text('\n'.join(build._NATIVE_SOURCES.direct_cmake_source(p)
        for p, path in build.DESKTOP_NATIVE_SOURCES.items() if p == path))
    for public, staged in build.DESKTOP_NATIVE_SOURCES.items():
        target = tmp_path / staged
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / public, target)
        sources[public] = build.digest(ROOT / public)
    return {'desktop_modal': True, 'adapter_sources': sources}


def test_no_recipe_real_desktop_shop_dependency(tmp_path):
    receipt = stage(tmp_path)
    assert set(SHOP) <= set(pointer.DESKTOP_SOURCES)
    assert profiles.RECIPE_DESKTOP_SOURCES == profiles.DESKTOP_SOURCES
    assert len(profiles.DESKTOP_SOURCES) == len(set(profiles.DESKTOP_SOURCES))
    # No Recipe transform or receipt participates in this validation.
    for mode in ('pointer', 'menu_keyboard'):
        bound = build.validate_pointer_sources(tmp_path, receipt, mode=mode, project=tmp_path)
        for public in SHOP:
            assert build.DESKTOP_NATIVE_SOURCES[public] in bound
            target = tmp_path / build.DESKTOP_NATIVE_SOURCES[public]
            original = target.read_bytes()
            target.unlink()
            with pytest.raises(ValueError, match='source (binding drift|missing)'):
                build.validate_pointer_sources(tmp_path, receipt, mode=mode, project=tmp_path)
            target.write_bytes(original + b'\n// staged drift\n')
            with pytest.raises(ValueError, match='source (binding drift|missing)'):
                build.validate_pointer_sources(tmp_path, receipt, mode=mode, project=tmp_path)
            target.write_bytes(original)


def test_real_shop_bridge_link_uses_canonical_desktop_sources(tmp_path):
    stage(tmp_path)
    # The isolated compile also needs the camera header used by UI coordinates.
    projection = 'native/at1_camera_projection.hpp'
    shutil.copy2(ROOT / projection, tmp_path / projection)
    coordinator = (tmp_path / 'native/at1_desktop_pointer.hpp').read_text()
    assert '#include "at1_shop_pointer.hpp"' in coordinator
    probe = tmp_path / 'shop-link.cpp'
    probe.write_text('''#include "at1_shop_pointer.hpp"
int main() {
    ps2::at1_shop_pointer::Bridge list("");
    ps2::at1_shop_pointer::QuantityBridge quantity("");
    ps2::at1_shop_pointer::ConfirmationBridge confirmation("");
}
''')
    command = [*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O0',
               '-I' + str(tmp_path / 'runtime/include'), '-I' + str(tmp_path / 'native'), str(probe),
               str(tmp_path / 'native/at1_shop_pointer.cpp'),
               str(tmp_path / 'native/at1_pointer.cpp'), '-o', str(tmp_path / 'shop-link')]
    result = subprocess.run(command, capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    subprocess.run([str(tmp_path / 'shop-link')], check=True, timeout=10)
