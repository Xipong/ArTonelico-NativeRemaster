"""Actual build/export boundaries with invented host-only runtime fixtures."""
from contextlib import contextmanager
from pathlib import Path
import zipfile

import pytest
import test_package_port as ep

ROOT = Path(__file__).resolve().parents[1]
build = ep.port.build_helper()
HEADERS = {'at1_input_lifecycle.hpp': 'host/at1_host_input.hpp',
           'at1_utf8.hpp': 'host/quickmenu.cpp'}


def test_ordinary_host_requires_mirrors_without_optional_game_ui(tmp_path):
    for name, consumer in HEADERS.items():
        ep.put(tmp_path, consumer, '#include "../runtime/include/' + name + '"\n')
        ep.put(tmp_path, 'runtime/include/' + name, (ROOT / 'native' / name).read_bytes())
    expected = {'native/' + name: ep.port.digest(ROOT / 'native' / name) for name in HEADERS}
    assert build.validate_native_sources(tmp_path) == expected
    path = tmp_path / 'runtime/include/at1_utf8.hpp'
    path.unlink()
    with pytest.raises(ValueError, match='missing or symlink'):
        build.validate_native_sources(tmp_path)
    path.write_text('// drift\n')
    with pytest.raises(ValueError, match='source mismatch'):
        build.validate_native_sources(tmp_path)
    path.unlink()
    path.symlink_to(ROOT / 'native/at1_utf8.hpp')
    with pytest.raises(ValueError, match='missing or symlink'):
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
            if active:
                ep.put(case.runtime, 'runtime/include/' + name, data)
            else:
                (case.runtime / 'runtime/include' / name).unlink()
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
                    assert archive.read('native/' + name) == archive.read('upstream/runtime/runtime/include/' + name)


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
            provenance['runtime_source']['modified_files'].pop('runtime/include/' + name)
        changed = case.rewrite_archive({
            'native/' + name: None,
            'upstream/runtime/runtime/include/' + name: None,
        }, remove_bindings)
        with pytest.raises(ValueError, match='archive complete runtime source inventory mismatch'):
            ep.port.verify_archive(changed)


@pytest.mark.parametrize('source', [True, False])
def test_self_contained_host_cannot_omit_native_profile_headers(tmp_path, monkeypatch, source):
    with host_case(tmp_path, monkeypatch, active=False) as case:
        result = case.call(source=source, success=False)
        assert 'missing regular input' in result['error']
        assert not case.destination.exists()


def test_only_real_includes_activate_host_support(tmp_path):
    ep.put(tmp_path, 'host/quickmenu.cpp', '/*\n#include "at1_utf8.hpp"\n*/\n// #include "at1_utf8.hpp"\n')
    assert build.host_support_sources(tmp_path) == {}
    ep.put(tmp_path, 'host/quickmenu.cpp', '#include "../runtime/include/at1_utf8.hpp"\n')
    assert build.host_support_sources(tmp_path) == {'native/at1_utf8.hpp': 'runtime/include/at1_utf8.hpp'}
