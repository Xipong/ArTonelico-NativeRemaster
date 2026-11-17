"""Native data registration/binding checks; no compiler/game/data payload."""
import importlib.util
from pathlib import Path
import shutil
import pytest
P=Path(__file__).resolve().parents[1]
spec=importlib.util.spec_from_file_location('data_build_contract',P/'tools/build_windows.py')
build=importlib.util.module_from_spec(spec);spec.loader.exec_module(build)


@pytest.fixture
def staged(tmp_path):
    for public,target in build.GAME_DATA_NATIVE_SOURCES.items():
        out=tmp_path/target;out.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(P/public,out)
    for name in ('host/game_data_boot.hpp','runtime/src/disc.cpp','runtime/include/ps2/disc.hpp'):
        out=tmp_path/name;out.parent.mkdir(parents=True,exist_ok=True);out.write_text('invented consumer\n')
    (tmp_path/'CMakeLists.txt').write_text('add_library(data runtime/src/at1_game_data_layout.cpp)\n')
    return tmp_path


def test_data_reader_canonical_sources_and_cmake_are_required(staged):
    assert build.validate_native_sources(staged)=={
        public:build.digest(P/public) for public in build.GAME_DATA_NATIVE_SOURCES}
    (staged/'CMakeLists.txt').write_text('# removed actual compiler consumer\n')
    with pytest.raises(ValueError,match='CMake consumer'):build.validate_native_sources(staged)


@pytest.mark.parametrize('mode',['missing','changed'])
def test_partial_or_stale_data_module_is_not_blessed(staged,mode):
    path=staged/'runtime/include/at1_game_data_layout.hpp'
    if mode=='missing':path.unlink()
    else:path.write_text('stale header\n')
    with pytest.raises(ValueError,match='source (missing|mismatch)'):build.validate_native_sources(staged)


def test_data_bootstrap_consumer_is_required(staged):
    (staged/'host/game_data_boot.hpp').unlink()
    with pytest.raises(ValueError,match='consumer missing'):build.validate_native_sources(staged)


def test_runtime_fixture_without_game_data_does_not_require_reader(tmp_path):
    assert build.validate_native_sources(tmp_path)=={}


def test_retired_pak_runtime_is_not_admitted(staged):
    (staged/'CMakeLists.txt').write_text('add_library(data runtime/src/at1_game_data_pak.cpp)\n')
    with pytest.raises(ValueError, match='retired AT1PAK runtime consumer'):
        build.validate_native_sources(staged)
