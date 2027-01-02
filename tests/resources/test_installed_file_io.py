"""Check installed file reads, seek, restoration, EOF and IOP module selection."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import os

import pytest
from native_fixture_build import run_native

from test_component_disc_reader import FIXTURE_ELF, SECTOR, layout_bytes, named_package, write_component
from test_native_file_io import CORE_IOP, RUNTIME, compile_iop_fixture
import program_image


@pytest.fixture(scope='module')
def executable(tmp_path_factory):
    return compile_iop_fixture(tmp_path_factory, 'installed-file-io', 'installed_file_io_cpu.cpp',
                               [CORE_IOP / 'io.cpp', RUNTIME.parent / 'core/runtime/src/os.cpp'],
                               ['-I' + str(RUNTIME.parent / 'host')])


def observe(executable, root, mode, *extra):
    run_native(executable, root, mode, *extra, timeout=60, drop_prefixes=('PS2_',))


def test_catalog_remount_and_checkpoint_resolve_current_files(executable, tmp_path):
    first, second = tmp_path / 'first', tmp_path / 'second'
    first.mkdir()
    named_package(first)
    # Same stable boot name and size, different bytes, sector and retained-file
    # ordinal. The second mount also removes one name and introduces another.
    boot = FIXTURE_ELF[:7].ljust(len(FIXTURE_ELF), b'B')
    rows = []
    offset = 0
    for name, payload in [('system/SYSTEM.CNF', (first / 'system/SYSTEM.CNF').read_bytes()),
                          ('system/MODULES/SECOND.IRX', b'S' * SECTOR), ('boot.elf', boot)]:
        write_component(second, name, payload)
        rows.append([offset, len(payload), hashlib.sha256(payload).hexdigest(), name])
        offset += len(payload)
        if tail := -offset % SECTOR:
            name = f'_disc/gap-{offset}.bin'
            path = second / name
            path.parent.mkdir(exist_ok=True)
            padding = bytes(tail)
            path.write_bytes(padding)
            rows.append([offset, tail, hashlib.sha256(padding).hexdigest(), name])
            offset += tail
    (second / 'disc.at1layout').write_bytes(layout_bytes(offset, rows))
    observe(executable, first, 'remount', second)


def test_installed_boot_reboot_and_streams_without_iso_metadata(executable, tmp_path):
    layout, rows = named_package(tmp_path)
    reboot = b'FILEIO\0'.ljust(32, b'\0') + b'PsIIfileio  3123\0PsIIloadfile3123\0'
    data = bytes(range(256)) * 8
    offset = 23 * SECTOR
    for path, payload in [('system/MODULES/IOPRP300.IMG', reboot),
                          ('_disc/gap-3.bin', bytes(SECTOR - len(reboot))),
                          ('audio/STREAM/FIXTURE.AFS', data), ('audio/voice/V0000.AFS', data[::-1])]:
        part = tmp_path / path
        part.parent.mkdir(parents=True, exist_ok=True)
        part.write_bytes(payload)
        rows.append([offset, len(payload), hashlib.sha256(payload).hexdigest(), path])
        offset += len(payload)
    layout.write_bytes(layout_bytes(offset, rows, 'e35baa27f64b60f05e9abb532b89fce19aedc1a3466c0d5329c77359bcc8cb0e'))
    observe(executable, tmp_path, 'fixture')


def test_installed_retail_boot_reboot_and_streams(executable):
    root = os.environ.get('AT1_INSTALLED_TEST_DATA', '')
    if not root:
        pytest.skip('AT1_INSTALLED_TEST_DATA selects a read-only imported retail tree')
    root = Path(root)
    tracked = [root / name for name in ('disc.at1layout', *program_image.PATHS,
                                       'assets/rpk/fpack/map.fp',
                                       'audio/STREAM/STREAM.AFS/tracks.at1', 'audio/voice/V0000.AFS',
                                       'system/SYSTEM.CNF', 'system/MODULES/IOPRP300.IMG')]
    before = [(p.stat().st_size, p.stat().st_mtime_ns) for p in tracked]
    observe(executable, root, 'retail')
    assert [(p.stat().st_size, p.stat().st_mtime_ns) for p in tracked] == before
