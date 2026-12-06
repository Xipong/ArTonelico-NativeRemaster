"""Installed RPK projection controls and one opt-in retail native differential."""
from contextlib import contextmanager
import hashlib
from importlib import import_module
from io import BytesIO
import json
import os
from pathlib import Path
import shlex
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
rpk = import_module('install_rpk_assets')


def sha(data):
    return hashlib.sha256(data).hexdigest()


class ProjectionTest(unittest.TestCase):
    def setUp(self):
        self.rows = ((2_048, 171, 'Event/open.evd'), (4_096, 1_233, 'res/picture/file.lzr'))
        elf = bytearray(256)
        at = 64
        va = 0x100000
        for i, (offset, size, name) in enumerate(self.rows):
            struct.pack_into('<III', elf, i * 12, va + at, offset // 2_048, size)
            raw = name.encode('ascii') + b'\0'
            elf[at:at + len(raw)] = raw
            at += len(raw)
        self.elf = bytes(elf)
        archive = bytearray(7000)
        for addr, size, _ in self.rows:
            archive[addr:addr + size] = bytes(n % 251 for n in range(size))
        self.archive = bytes(archive)
        self.controls = patch.multiple(
            rpk, ARCHIVE_BYTES=len(self.archive), ARCHIVE_SHA256=sha(self.archive),
            ELF_BYTES=len(elf), ELF_SHA256=sha(elf), ELF_TABLE_OFFSET=0, ELF_LOAD=(0, va, len(elf)),
            GAP_BYTES=len(archive) - sum(row[1] for row in self.rows), COUNT=len(self.rows), CHUNK_BYTES=751,
        )
        self.controls.start()
        self.addCleanup(self.controls.stop)

    def test_import_and_verify_named_files_against_the_retail_archive(self):
        writes, reads = {}, []

        @contextmanager
        def output(name):
            dest = BytesIO()
            yield dest
            self.assertNotIn(name, writes)
            writes[name] = dest.getvalue()

        @contextmanager
        def member(name, size):
            self.assertEqual(len(writes[name]), size)
            yield BytesIO(writes[name])

        def read(at, size):
            self.assertLessEqual(size, 751)
            self.assertEqual(at, sum(reads))
            reads.append(size)
            return self.archive[at:at + size]

        logical = hashlib.sha256(b'ISO prefix')
        receipt = rpk.plan_original(read, self.elf, output, logical)
        self.assertEqual(sum(reads), len(self.archive))
        self.assertEqual(logical.hexdigest(), sha(b'ISO prefix' + self.archive))
        self.assertEqual(receipt, rpk.scan_original(BytesIO(self.archive), self.elf))
        self.assertEqual(writes, {
            'Event/open.evd': self.archive[2048:2219], 'res/picture/file.lzr': self.archive[4096:5329],
        })
        bank = rpk.InstalledRpk(self.elf)
        self.assertEqual(tuple(bank.members), self.rows)
        self.assertEqual(bank.verify(member), receipt)
        writes['Event/open.evd'] = bytes(171)  # same name and length, different payload
        with self.assertRaisesRegex(ValueError, 'reconstruct'):
            bank.verify(member)

    def test_refuses_wrong_binding_short_source_and_aliases(self):
        with self.assertRaisesRegex(ValueError, 'actual boot ELF'):
            rpk.scan_original(BytesIO(self.archive), self.elf[:-1] + b'x')
        with self.assertRaisesRegex(ValueError, 'retail RPK size'):
            rpk.scan_original(BytesIO(self.archive[:-1]), self.elf)
        with self.assertRaisesRegex(ValueError, 'short read'):
            rpk.plan_original(lambda at, n: self.archive[at:at + n - 1], self.elf)
        with self.assertRaisesRegex(ValueError, 'retail RPK content'):
            rpk.scan_original(BytesIO(self.archive[:-1] + b'x'), self.elf)
        with self.assertRaisesRegex(ValueError, 'actual boot ELF'):
            rpk.InstalledRpk(self.elf[:-1])
        for path in ('../file', '/absolute/file', 'x/LPT5.png', 'x\\file', 'x/stem.', 'Event/open.evd/child', 'event/other'):
            with self.subTest(path=path), self.assertRaises(ValueError):
                rpk._check_rows([self.rows[0], (4096, 1233, path)])
        with self.assertRaisesRegex(ValueError, 'overlapping'):
            rpk._check_rows([self.rows[0], (2048, 1233, self.rows[1][2])])

    @unittest.skipUnless(sys.platform == 'linux', 'installed catalog requires POSIX source handles')
    def test_installed_translation_source_uses_the_verified_archive(self):
        import artonelico_resources as ar

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'boot.elf').write_bytes(self.elf)
            for offset, size, name in self.rows:
                path = root / rpk.PHYSICAL_PATH / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(self.archive[offset:offset + size])
            source = ar.InstalledSource(root)
            self.assertEqual(source.binding["rpk_sha256"], sha(self.archive))
            self.assertEqual(source.entries, ar.read_retail_index(self.elf, len(self.archive)))
            for i, entry in enumerate(source.entries):
                offset, size, name = self.rows[i]
                self.assertEqual((entry.offset, entry.size, entry.name, entry.table_offset),
                                 (offset, size, name, i * 12))
                self.assertEqual(source.read(entry), self.archive[offset:offset + size])
            with self.assertRaisesRegex(ar.FormatError, 'exceeds its archive'):
                ar.read_retail_index(self.elf, self.rows[-1][0] + self.rows[-1][1] - 1)
            last = source.entries[-1]
            (root / rpk.PHYSICAL_PATH / last.name).write_bytes(bytes(last.size))
            with self.assertRaisesRegex(ar.FormatError, 'changed'):
                source.read(last)
            with self.assertRaisesRegex(ValueError, 'reconstruct'):
                ar.InstalledSource(root)

    @unittest.skipUnless(sys.platform == 'linux', 'POSIX offline install authority required')
    def test_staged_installer_never_overwrites_and_verifier_rejects_links(self):
        with tempfile.TemporaryDirectory(prefix='at1-rpk-synthetic ') as tmp:
            tmp = Path(tmp)
            source, elf, dest = (tmp / n for n in ('original-rpk', 'boot.elf', 'assets/rpk'))
            dest.parent.mkdir()
            source.write_bytes(self.archive[:-1] + b'x')
            elf.write_bytes(self.elf)
            with self.assertRaisesRegex(ValueError, 'retail RPK content'):
                rpk.install(source, elf, dest)
            self.assertEqual(list(dest.parent.iterdir()), [])
            source.write_bytes(self.archive)
            self.assertEqual(rpk.install(source, elf, dest), rpk.validate(dest, elf))
            with self.assertRaisesRegex(FileExistsError, 'output already exists'):
                rpk.install(source, elf, dest)
            path = dest / 'Event/open.evd'
            path.rename(tmp / 'elsewhere')
            path.symlink_to(tmp / 'elsewhere')
            with self.assertRaisesRegex(ValueError, 'not a regular file'):
                rpk.validate(dest, elf)


@pytest.fixture(scope='module')
def native_named_reader(tmp_path_factory):
    native = ROOT / 'native'
    binary = tmp_path_factory.mktemp('installed-named-rpk') / 'named-rpk'
    subprocess.run([
        *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
        '-I' + str(native), ROOT / 'tests/resources/installed_rpk_named_cpu.cpp',
        native / 'at1_game_data_layout.cpp', '-o', binary,
    ], check=True, timeout=60)
    return binary


def test_native_named_events_on_installed_layout(native_named_reader):
    data = os.environ.get('AT1_INSTALLED_TEST_DATA')
    events = os.environ.get('AT1_EVENT_RETAIL_DIR')
    if not data or not events:
        pytest.skip('set AT1_INSTALLED_TEST_DATA and AT1_EVENT_RETAIL_DIR for the pinned layout and independent event witnesses')
    subprocess.run([native_named_reader, Path(data) / 'disc.at1layout', events], check=True, timeout=60)


@unittest.skipUnless(sys.platform == 'linux' and os.environ.get('AT1_RPK_SOURCE') and os.environ.get('AT1_RPK_ELF'),
                     'set AT1_RPK_SOURCE and AT1_RPK_ELF to read-only retail inputs; Linux/WSL only')
class RetailNativeDifferential(unittest.TestCase):
    def test_retail_split_and_exact_native_reads(self):
        archive, elf = (Path(os.environ[n]) for n in ('AT1_RPK_SOURCE', 'AT1_RPK_ELF'))
        before = {p: rpk._stamp(p.stat()) for p in (archive, elf)}
        native = ROOT / 'native'
        with tempfile.TemporaryDirectory(prefix='at1-rpk-retail ') as dirname:
            tmp = Path(dirname)
            dest = tmp / rpk.PHYSICAL_PATH
            dest.parent.mkdir()
            fixture = tmp / 'rpk-check'
            subprocess.run([
                *shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20', '-O2', '-Wall', '-Wextra',
                '-Werror', '-fsanitize=undefined', '-fno-sanitize-recover=all', '-I' + str(native),
                ROOT / 'tests/resources/native_installed_rpk_cpu.cpp', '-o', fixture,
            ], check=True, timeout=60)
            install = [sys.executable, '-B', ROOT / 'tools/install_rpk_assets.py',
                       '--source', archive, '--elf', elf, '--output', dest]
            receipt = json.loads(subprocess.check_output(install, timeout=180))
            self.assertEqual(receipt['members'], 2_805)
            self.assertEqual(receipt['archive_size'], 1_366_632_448)
            files = {p.relative_to(dest).as_posix(): p.stat().st_size for p in dest.rglob('*') if p.is_file()}
            self.assertEqual(files, {row['path']: row['size'] for row in receipt['files']})
            self.assertEqual(sum(files.values()), 1_366_632_448 - 2_182_512)
            self.assertFalse((tmp / rpk.COMPONENT_PATH).exists())
            ranges = tmp / 'ranges.tsv'
            ranges.write_text(''.join(f"{row['offset']}\t{row['size']}\t{row['path']}\n"
                                      for row in receipt['files'] if 'offset' in row), encoding='ascii')
            subprocess.run([fixture, archive, dest, ranges, elf], check=True, timeout=120)
        self.assertEqual(before, {p: rpk._stamp(p.stat()) for p in (archive, elf)})
