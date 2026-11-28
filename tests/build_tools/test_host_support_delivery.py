"""Actual build/export boundaries with invented host-only runtime fixtures."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from contextlib import contextmanager
import zipfile

import pytest
import test_package_port as ep

ROOT = Path(__file__).resolve().parents[2]
build = ep.port.build_helper()
HEADERS = {'at1_input_lifecycle.hpp': 'host/at1_host_input.hpp',
           'at1_utf8.hpp': 'host/quickmenu.cpp'}


def test_ordinary_host_requires_canonical_headers_without_optional_game_ui(tmp_path):
    for name, consumer in HEADERS.items():
        ep.put(tmp_path, consumer, '#include "' + name + '"\n')
    cmake = ep.put(tmp_path, 'CMakeLists.txt', '\n'.join(
        '${AT1_NATIVE_SOURCE_DIR}/' + name for name in HEADERS) + '\n')
    expected = {'native/' + name: ep.port.digest(ROOT / 'native' / name) for name in HEADERS}
    assert build.validate_native_sources(tmp_path) == expected
    original = cmake.read_text()
    cmake.write_text(original.replace('${AT1_NATIVE_SOURCE_DIR}/at1_utf8.hpp', ''))
    with pytest.raises(ValueError, match='source absent from runtime CMake consumer'):
        build.validate_native_sources(tmp_path)
    cmake.write_text(original)
    path = ep.put(tmp_path, 'runtime/include/at1_utf8.hpp', '// stale copy\n')
    with pytest.raises(ValueError, match='retired native runtime mirror'):
        build.validate_native_sources(tmp_path)
    path.unlink()
    path.symlink_to(ROOT / 'native/at1_utf8.hpp')
    with pytest.raises(ValueError, match='retired native runtime mirror'):
        build.validate_native_sources(tmp_path)


@contextmanager
def host_case(tmp_path, monkeypatch, *, active=True):
    monkeypatch.setenv('AGENT_RUN_DIR', str(tmp_path))
    monkeypatch.setenv('AGENT_OUT_DIR', str(tmp_path))
    case = ep.ExportTests()
    case.setUp()
    try:
        for name, consumer in HEADERS.items():
            data = (ROOT / 'native' / name).read_bytes()
            ep.put(case.project, 'native/' + name, data)
            ep.put(case.runtime, consumer, '#include "' + name + '"\n' if active else '// self-contained legacy host\n')
            if not active:
                (case.project / 'native' / name).unlink()
        case.rebind_runtime_receipt()
        yield case
    finally:
        case.doCleanups()


@pytest.mark.parametrize('source', [True, False])
def test_complete_native_exports_bind_host_support_headers(tmp_path, monkeypatch, source):
    with host_case(tmp_path, monkeypatch) as case:
        case.call(source=source)
        manifest = ep.port.verify_archive(case.destination)
        assert 'texture_label_source_files' in manifest['provenance']
        for name in HEADERS:
            assert 'native/' + name in manifest['provenance']['canonical_native_sources']
        if source:
            with zipfile.ZipFile(case.destination) as archive:
                for name in HEADERS:
                    assert archive.read('native/' + name) == (ROOT / 'native' / name).read_bytes()
                    assert 'upstream/runtime/runtime/include/' + name not in archive.namelist()


def test_player_refuses_unbound_host_dependency(tmp_path, monkeypatch):
    with host_case(tmp_path, monkeypatch) as case:
        case.native_receipt['canonical_native_sources'].pop('native/at1_utf8.hpp')
        ep.json_put(case.nb, 'build-receipt.json', case.native_receipt)
        assert 'complete native producer/source inventory mismatch' in case.call(success=False)['error']


def test_source_consumer_still_requires_headers_after_records_are_removed(tmp_path, monkeypatch):
    with host_case(tmp_path, monkeypatch) as case:
        case.call(source=True)
        name = 'at1_input_lifecycle.hpp'
        def remove_bindings(manifest):
            provenance = manifest['provenance']
            provenance['canonical_native_sources'].pop('native/' + name)
        changed = case.rewrite_archive({'native/' + name: None}, remove_bindings)
        with pytest.raises(ValueError, match='archive complete native source inventory mismatch'):
            ep.port.verify_archive(changed)


@pytest.mark.parametrize('source', [True, False])
def test_self_contained_host_cannot_omit_native_profile_headers(tmp_path, monkeypatch, source):
    with host_case(tmp_path, monkeypatch, active=False) as case:
        result = case.call(source=source, success=False)
        assert 'canonical native/runtime source missing' in result['error']
        assert not case.destination.exists()


def test_only_real_includes_activate_host_support(tmp_path):
    ep.put(tmp_path, 'host/quickmenu.cpp', '/*\n#include "at1_utf8.hpp"\n*/\n// #include "at1_utf8.hpp"\n')
    assert build.host_support_sources(tmp_path) == {}
    ep.put(tmp_path, 'host/quickmenu.cpp', '#include "../runtime/include/at1_utf8.hpp"\n')
    assert build.host_support_sources(tmp_path) == {'native/at1_utf8.hpp': 'native/at1_utf8.hpp'}
