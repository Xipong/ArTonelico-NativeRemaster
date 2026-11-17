"""Actual AT1PAK/ISO backend with synthetic ELF admission boundary.

Expected TIM2 bytes use independently authored literals, not another decoder.
Private original-AOT evidence is a separate gate, not implied by these tests.
"""
import contextlib
import copy
from pathlib import Path
import unittest
from unittest.mock import patch
import test_extract_native_audio_modules as audio
from test_native_resource_manifest import producer, ar, package_fixture

class NativeDiscResources(unittest.TestCase):
    def setUp(self):
        self.fixture = audio.ExtractModulesTest()
        self.fixture.setUp()
        self.addCleanup(self.fixture.doCleanups)
        self.root = self.fixture.root
        self.expected, self.receipt, self.members, self.pack, self.source, self.refs, _ = package_fixture(self.root/'assets', 2)
        self.fixture.put((10000+self.source.sector)*2048, self.pack)
        self.fixture.save()
        self.stack = contextlib.ExitStack(); self.addCleanup(self.stack.close)
        self.stack.enter_context(patch.object(producer, 'bound_elf', return_value=self.fixture.elf.read_bytes()))
        self.stack.enter_context(patch.object(ar, 'read_elf_index', return_value=[]))
        self.stack.enter_context(patch.object(producer.registry, 'fp_tables', return_value=[(17,self.source,0,0x200,self.members)]))
    def build(self):
        return producer.build(self.fixture.elf, None, self.refs, root_name=self.source.name, native_disc=self.fixture.pak)
    def test_actual_backend_and_old_rpk_byte_parity(self):
        blob, receipt = self.build()
        self.assertEqual(blob, self.expected)
        evidence = receipt.pop('source_read')
        self.assertEqual(receipt, self.receipt)
        self.assertFalse(evidence['whole_disc_sha256_verified'])
        self.assertEqual(evidence['bytes_read'], len(self.pack))
        rpk = self.root/'RPK.BIN'; rpk.write_bytes(bytes(self.source.offset)+self.pack)
        self.assertEqual(producer.build(self.fixture.elf,rpk,self.refs,root_name=self.source.name), (blob,receipt))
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
        self.fixture.put(100*2048,b'X'); self.fixture.save()
        with self.assertRaisesRegex(ValueError,'boot mismatch'): self.build()
    def test_accessed_crc_corruption(self):
        offset = self.fixture.offsets[((10000+self.source.sector)*2048)//audio.m.BLOCK]
        with self.fixture.pak.open('r+b') as f:
            f.seek(offset); old=f.read(1); f.seek(offset); f.write(bytes([old[0]^1]))
        with self.assertRaises(ValueError): self.build()
    def test_exclusive_sources(self):
        with self.assertRaisesRegex(ValueError,'exactly one'):
            producer.build(self.fixture.elf,self.fixture.pak,self.refs,native_disc=self.fixture.pak)
    def test_source_closure_current_legacy(self):
        import package_port as package
        root=Path(__file__).resolve().parents[1]
        read=lambda name:(root/name).read_bytes() if (root/name).exists() else b''
        current=package.slice_source_tools(read('tools/asset_registry.py'),read=read)
        self.assertTrue(set(producer.rp.DISC_INPUTS)<=set(current))
        legacy=lambda name:b'' if name=='tools/build_native_resources.py' else read(name)
        self.assertTrue(set(producer.rp.DISC_INPUTS).isdisjoint(package.slice_source_tools(read('tools/asset_registry.py'),read=legacy)))
        self.assertTrue(set(producer.rp.DISC_INPUTS)<=set(producer.rp.build_inputs(root)))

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
