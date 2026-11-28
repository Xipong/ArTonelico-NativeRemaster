"""Observe actual positioned system calls on installed assets, without guest execution."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import os
import subprocess

import pytest

from test_component_disc_reader import SECTOR, layout_bytes, named_package
from test_native_file_io import RUNTIME, compile_fixture

pytestmark = pytest.mark.skipif(sys.platform != 'linux', reason='Linux pread link wrapper')


@pytest.fixture(scope='module')
def executable(tmp_path_factory):
    return compile_fixture(tmp_path_factory, 'installed-file-io', 'installed_file_io_cpu.cpp',
                           [RUNTIME / 'src/iop/io.cpp'],
                           ['-I' + str(RUNTIME.parent / 'host'), '-Wl,--wrap=pread'])


def observe(executable, root, mode):
    env = {k: v for k, v in os.environ.items() if not k.startswith('PS2_')}
    result = subprocess.run([executable, root, mode], capture_output=True, text=True, env=env, timeout=60)
    assert result.returncode == 0, result.stdout + result.stderr
    print(result.stdout.strip())


def test_installed_boot_reboot_and_streams_without_iso_metadata(executable, tmp_path):
    layout, rows = named_package(tmp_path)
    reboot = b'FILEIO\0'.ljust(32, b'\0') + b'PsIIfileio  3123\0PsIIloadfile3123\0'
    data = bytes(range(256)) * 8
    offset = 23 * SECTOR
    for path, payload in [('system/MODULES/IOPRP300.IMG', reboot),
                          ('_disc/gap-3.bin', bytes(SECTOR - len(reboot))),
                          ('audio/STREAM/STREAM.AFS', data), ('audio/voice/V0000.AFS', data[::-1])]:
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
    tracked = [root / name for name in ('disc.at1layout', 'boot.elf', 'assets/RPK.BIN',
                                       'audio/STREAM/STREAM.AFS', 'audio/voice/V0000.AFS',
                                       'system/SYSTEM.CNF', 'system/MODULES/IOPRP300.IMG', '_disc/gap-0.bin')]
    before = [(p.stat().st_size, p.stat().st_mtime_ns) for p in tracked]
    observe(executable, root, 'retail')
    assert [(p.stat().st_size, p.stat().st_mtime_ns) for p in tracked] == before
