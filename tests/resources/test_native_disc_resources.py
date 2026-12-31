"""Actual retail ISO backend with synthetic ELF admission boundary.

Expected TIM2 bytes use independently authored literals, not another decoder.
Private original-AOT evidence is a separate gate, not implied by these tests.
"""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import contextlib
import copy
import unittest
from unittest.mock import patch
import tempfile
from resource_elf_fixture import fake_elf
from test_native_resource_manifest import producer, ar, package_fixture

class NativeDiscResources(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.expected, self.receipt, self.members, self.pack, self.source, self.refs, _ = package_fixture(self.root/'assets', 2)
        self.elf = self.root/'boot.elf'
        self.elf.write_bytes(fake_elf([self.source]))
        self.iso = self.root/'source.iso'
        def dual(value, width):
            return value.to_bytes(width, 'little') + value.to_bytes(width, 'big')
        def record(name, sector, size, directory=False):
            row = bytearray((34 + len(name)) & ~1)
            row[0], row[32] = len(row), len(name)
            row[33:33 + len(name)] = name
            row[2:10] = dual(sector, 4)
            row[10:18] = dual(size, 4)
            row[25] = 2 if directory else 0
            row[28:32] = dual(1, 2)
            return row
        with self.iso.open('wb') as image:
            pvd = bytearray(2048)
            pvd[:7] = b'\x01CD001\x01'
            pvd[80:88] = dual(10000 + (self.source.offset + len(self.pack)) // 2048, 4)
            pvd[120:128] = dual(1, 2) * 2
            pvd[128:132] = dual(2048, 2)
            pvd[156:190] = record(b'\0', 32, 2048, True)
            image.seek(16 * 2048)
            image.write(pvd)
            image.seek(32 * 2048)
            image.write(record(b'SLPS_256.04;1', 100, self.elf.stat().st_size))
            image.write(record(b'RPK.BIN;1', 10000, self.source.offset + len(self.pack)))
            image.seek(100 * 2048)
            image.write(self.elf.read_bytes())
            image.seek(10000 * 2048 + self.source.offset)
            image.write(self.pack)
        self.stack = contextlib.ExitStack(); self.addCleanup(self.stack.close)
        self.stack.enter_context(patch.object(producer, 'bound_elf', return_value=ar.ElfImage(self.elf.read_bytes())))
        self.stack.enter_context(patch.object(ar, 'read_retail_index', return_value=[]))
        self.stack.enter_context(patch.object(producer.registry, 'fp_tables', return_value=[(17,self.source,0,0x200,self.members)]))
    def build(self):
        return producer.build(self.elf, None, self.refs, root_name=self.source.name, native_disc=self.iso)
    def test_actual_backend_and_old_rpk_byte_parity(self):
        blob, receipt = self.build()
        self.assertEqual(blob, self.expected)
        evidence = receipt.pop('source_read')
        self.assertEqual(receipt, self.receipt)
        self.assertFalse(evidence['whole_disc_sha256_verified'])
        self.assertEqual(evidence['bytes_read'], len(self.pack))
        rpk = self.root/'RPK.BIN'; rpk.write_bytes(bytes(self.source.offset)+self.pack)
        self.assertEqual(producer.build(self.elf,rpk,self.refs,root_name=self.source.name), (blob,receipt))
    def test_bounded_evidence_scope_is_validated(self):
        _, receipt = self.build()
        producer.rp.package_binding(receipt, producer.PROFILE)
        for key, value in (('bytes_read',1), ('iso_logical_offset',1),
                           ('whole_disc_sha256_verified',True),
                           ('boot_matches_verified_elf',1), ('extra','claim')):
            bad=copy.deepcopy(receipt);bad['source_read'][key]=value
            with self.assertRaises(ValueError):
                producer.rp.package_binding(bad,producer.PROFILE)
    def test_reference_mismatch_still_refused(self):
        (self.refs/self.members[0].name.removesuffix('.lzr')).write_bytes(b'not original reference')
        with self.assertRaises(ValueError): self.build()
    def test_embedded_boot_mismatch(self):
        with self.iso.open('r+b') as image:
            image.seek(100 * 2048)
            image.write(b'X')
        with self.assertRaisesRegex(ValueError,'boot mismatch'): self.build()
    def test_damaged_disc_root_cannot_supply_resources(self):
        root_offset = 32 * 2048
        with self.iso.open('rb') as source:
            source.seek(root_offset)
            root = source.read(2048)
        first_record = root[0]
        second = root_offset + first_record
        cases = [(16*2048, b'X'), (second + 25, b'\x80'), (second, b'\0'),
                 (second + 10, (0xffffffff).to_bytes(4, 'little')),
                 (second + root[first_record], root[first_record:first_record + root[first_record]])]
        for offset, damage in cases:
            with self.subTest(offset=offset), self.iso.open('r+b') as source:
                source.seek(offset)
                original = source.read(len(damage))
                source.seek(offset)
                source.write(damage)
                source.flush()
                try:
                    with self.assertRaises(ValueError):
                        self.build()
                finally:
                    source.seek(offset)
                    source.write(original)

    def test_exclusive_sources(self):
        with self.assertRaisesRegex(ValueError,'exactly one'):
            producer.build(self.elf,self.iso,self.refs,native_disc=self.iso)

if __name__=='__main__': unittest.main()


def test_private_original_reference_native_disc_to_session(tmp_path, monkeypatch):
    """Optional private gate, independent original-only reference required."""
    import hashlib,json,os,struct
    import pytest
    import test_edit_native_resources as edit_tests
    proof_path=os.environ.get('AT1_NONFONT_REFERENCE_PROOF')
    disc=os.environ.get('AT1_NATIVE_DISC')
    elf=os.environ.get('AT1_ELF')
    if not all((proof_path,disc,elf)):
        pytest.skip('private original-AOT reference/disc/ELF not supplied')
    proof=json.loads(Path(proof_path).read_text())
    # Explicit retail member selection, not the font bootstrap or a self-generated reference.
    logical='res/TIM/battle/AT_BATTLE.tm2'
    reference=Path(proof['decoded_path'])
    raw=reference.read_bytes()
    assert hashlib.sha256(raw).hexdigest()==proof['decoded_sha256']
    assert proof['compressed_sha256']=='2274371ef3cb1ed2f320950b87552738709c7bd284e5c0a2dce9097a8590a15e'
    assert proof['original_only'] is True
    assert proof['elf_sha256']==producer.ELF_SHA256
    refs=tmp_path/'references';path=refs/logical;path.parent.mkdir(parents=True);path.write_bytes(raw)
    baseline=tmp_path/'import.at1res';receipt=tmp_path/'import.json';header=tmp_path/'import.hpp'
    record=producer.produce(elf,None,refs,baseline,receipt,root_name='fpack/battle.fp',
                            includes=[logical+'.lzr'],manifest_header=header,native_disc=disc)
    assert record['asset_count']==1 and record['root_ordinal']==2355
    assert record['assets'][0]['source_ordinal']==11
    assert record['assets'][0]['sha256']==proof['decoded_sha256']
    original=baseline.read_bytes()
    payload=bytearray(raw)
    picture=edit_tests.edit.inspect_tim2(payload)['pictures'][0]
    start=picture['offset']+struct.unpack_from('<H',payload,picture['offset']+12)[0]
    payload[start]^=1
    monkeypatch.setattr(edit_tests,'resized',lambda:bytes(payload))
    session=tmp_path/'session-proof';session.mkdir()
    edit_tests.test_producer_generated_header_actual_session(
        (original,record,producer.PROFILE),session,True)
    assert baseline.read_bytes()==original and path.read_bytes()==raw
