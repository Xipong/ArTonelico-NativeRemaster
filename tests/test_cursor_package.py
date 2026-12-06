"""Embedded cursor build inputs remain source-bound; PLAYER needs no loose files."""
import importlib.util
import json
import os
import re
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


@pytest.fixture(params=[False, True], ids=['legacy-loose', 'embedded'])
def case(request):
    value = fixture.ExportTests('runTest')
    value.setUp()
    try:
        fixture.put(value.runtime, 'host/at1_cursor.hpp', '// fixture window cursor consumer\n')
        value.embedded_cursors = request.param
        if value.embedded_cursors:
            fixture.put(value.runtime, 'cmake/embed-cursors.cmake', '# fixture embedded cursor producer\n')
        for name in port.CURSOR_FILES:
            data = (ROOT / name).read_bytes()
            fixture.put(value.project, name, data)
            if not value.embedded_cursors:
                fixture.put(value.nb, name, data)
        for name in ('assets/cursors/at1-crystal.svg', 'tools/build_input_cursor.py'):
            fixture.put(value.project, name, (ROOT / name).read_bytes())
        value.native_receipt['cursor_assets'] = {n: port.binding(value.project / n) for n in port.CURSOR_FILES}
        if not value.embedded_cursors:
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
            if not source and case.embedded_cursors:
                assert not any(n.startswith('assets/cursors/') for n in archive.namelist())
                continue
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
    path = (case.project if case.embedded_cursors else case.nb) / name
    if damage == 'missing':
        path.unlink()
    elif damage == 'bytes':
        path.write_bytes(b'wrong cursor bytes')
    else:
        case.native_receipt['cursor_assets'][name]['sha256'] = '0' * 64
        fixture.json_put(case.nb, 'build-receipt.json', case.native_receipt)
    case.call(success=False)


def generate_cursor_header(assets, header, *, check=True):
    return subprocess.run(['cmake', f'-DAT1_CURSOR_ASSETS={assets}',
                           f'-DAT1_CURSOR_HEADER={header}', '-P',
                           ROOT / 'upstream/runtime/cmake/embed-cursors.cmake'],
                          check=check, capture_output=True, text=True)


def test_cursor_generator_rejects_invalid_source(tmp_path):
    assets = tmp_path / 'source assets'
    shutil.copytree(ROOT / 'assets/cursors', assets)
    header = tmp_path / 'generated dir' / 'at1_cursor_art.hpp'
    generate_cursor_header(assets, header)
    valid = header.read_bytes()
    for size in (32, 48, 64):
        block = valid.split(f'rgba{size}[] = {{'.encode(), 1)[1].split(b'};', 1)[0]
        pixels = bytes(int(value, 16) for value in re.findall(rb'0x([0-9a-f]{2})', block))
        assert pixels == (assets / f'at1-crystal-{size}.rgba').read_bytes()[20:]
    timestamp = header.stat().st_mtime_ns
    generate_cursor_header(assets, header)
    assert header.read_bytes() == valid and header.stat().st_mtime_ns == timestamp
    header.unlink()
    generate_cursor_header(assets, header)
    assert header.read_bytes() == valid
    member = assets / 'at1-crystal-64.rgba'
    data = bytearray(member.read_bytes())
    member.unlink()
    assert generate_cursor_header(assets, header, check=False).returncode
    data[12] ^= 1
    member.write_bytes(data)
    failed = generate_cursor_header(assets, header, check=False)
    assert failed.returncode and member.name in failed.stderr


def test_sdl_selects_embedded_sizes_without_loose_files(tmp_path):
    from sdl_host_build import sdl_flags

    cflags, libs = sdl_flags()
    generated = tmp_path / 'generated'
    generate_cursor_header(ROOT / 'assets/cursors', generated / 'at1_cursor_art.hpp')
    exe = tmp_path / 'cursor'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'c++')), '-std=c++20', *cflags,
                    '-I' + str(ROOT / 'upstream/runtime/host'), '-I' + str(generated),
                    ROOT / 'tests/input/native_window_cursors.cpp', *libs, '-o', exe], check=True)
    # No assets or generated header beside the executable or in its cwd.
    shutil.rmtree(generated)
    subprocess.run([exe], cwd=tmp_path, env={**os.environ, 'SDL_VIDEODRIVER': 'dummy'}, check=True)
