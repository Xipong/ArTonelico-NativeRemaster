"""Own cursor payload is required, source-bound and portable in both archives."""
import importlib.util
import json
import os
import shlex
import shutil
import subprocess
from pathlib import Path
import zipfile

import pytest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('_cursor_export_fixture', ROOT / 'tests/test_package_port.py')
fixture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixture)
port = fixture.port


@pytest.fixture
def case():
    value = fixture.ExportTests('runTest')
    value.setUp()
    try:
        fixture.put(value.runtime, 'host/at1_cursor.hpp', '// fixture window cursor consumer\n')
        for name in port.CURSOR_FILES:
            data = (ROOT / name).read_bytes()
            fixture.put(value.project, name, data)
            fixture.put(value.nb, name, data)
        for name in ('assets/cursors/at1-crystal.svg', 'tools/build_input_cursor.py'):
            fixture.put(value.project, name, (ROOT / name).read_bytes())
        value.native_receipt['cursor_assets'] = {n: port.binding(value.project / n) for n in port.CURSOR_FILES}
        value.native_receipt['payload'].update({n: port.binding(value.nb / n) for n in port.CURSOR_FILES})
        value.rebind_runtime_receipt()
        yield value
    finally:
        value.doCleanups()


def test_matching_cursor_player_source_and_missing_archive_member(case):
    for source in (False, True):
        case.destination = case.root / ('cursor-source.zip' if source else 'cursor-player.zip')
        case.call(source=source)
        port.verify_archive(case.destination)
        with zipfile.ZipFile(case.destination) as archive:
            assert set(port.CURSOR_FILES) <= set(archive.namelist())
            if source:
                assert 'assets/cursors/at1-crystal.svg' in archive.namelist()
                assert 'tools/build_input_cursor.py' in archive.namelist()
            members = {n: archive.read(n) for n in archive.namelist()}
        # Self-consistent ZIP/file inventory must not conceal an omitted cursor.
        del members[port.CURSOR_FILES[1]]
        manifest = json.loads(members['package-manifest.json'])
        del manifest['files'][port.CURSOR_FILES[1]]
        members['package-manifest.json'] = json.dumps(manifest).encode()
        broken = case.root / ('missing-source.zip' if source else 'missing-player.zip')
        with zipfile.ZipFile(broken, 'w') as archive:
            for name, data in members.items():
                archive.writestr(name, data)
        with pytest.raises(ValueError, match='missing|required|cursor'):
            port.verify_archive(broken)


@pytest.mark.parametrize('damage', ['missing', 'bytes', 'producer'])
def test_cursor_payload_or_producer_drift_refused(case, damage):
    name = port.CURSOR_FILES[0]
    if damage == 'missing':
        (case.nb / name).unlink()
    elif damage == 'bytes':
        (case.nb / name).write_bytes(b'wrong cursor bytes')
    else:
        case.native_receipt['cursor_assets'][name]['sha256'] = '0' * 64
        fixture.json_put(case.nb, 'build-receipt.json', case.native_receipt)
    case.call(success=False)


def test_sdl_selects_all_delivered_sizes_and_rejects_a_partial_set(tmp_path):
    from sdl_host_build import sdl_flags

    cflags, libs = sdl_flags()
    exe = tmp_path / 'cursor'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', *cflags,
                    '-I' + str(ROOT / 'native'), '-I' + str(ROOT / 'upstream/runtime/host'),
                    ROOT / 'tests/input/native_window_cursors.cpp', *libs, '-o', exe], check=True)
    complete = ROOT / 'assets/cursors'
    partial = tmp_path / 'incomplete'
    shutil.copytree(complete, partial)
    member = partial / 'at1-crystal-64.rgba'
    member.unlink()
    for damage in ('missing', 'wrong hotspot'):
        if damage == 'wrong hotspot':
            data = bytearray((complete / member.name).read_bytes())
            data[12] ^= 1
            member.write_bytes(data)
        result = subprocess.run([exe, complete, partial], env={**os.environ, 'SDL_VIDEODRIVER': 'dummy'},
                                check=True, capture_output=True, text=True)
        assert member.name in result.stdout
