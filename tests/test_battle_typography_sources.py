import copy
import importlib.util
from pathlib import Path
import unittest
ROOT=Path(__file__).resolve().parents[1]
spec=importlib.util.spec_from_file_location('audit',ROOT/'tools/inspect_battle_typography_sources.py')
audit=importlib.util.module_from_spec(spec);spec.loader.exec_module(audit)
class SourceTests(unittest.TestCase):
    def manifest(self):
        return {'elf_sha256':audit.ELF_SHA,'textures':[{'source':{
            'root_ordinal':2355,'member_ordinal':11,'root_name':'fpack/battle.fp',
            'member_name':audit.ATLAS+'.lzr','extent_sha256':audit.EXTENT_SHA,
            'extent_offset':1256851456,'extent_size':10267}}]}
    def test_replacement_is_not_original(self):
        m=self.manifest();m['textures']*=2
        r=audit.verify_manifest(m)
        self.assertEqual(r['replacement_variants'],2)
        self.assertFalse(r['original_pixels_verified'])
    def test_wrong_source_rejected(self):
        for key in ('extent_sha256','extent_offset','extent_size','member_name','root_name'):
            m=self.manifest();m['textures'][0]['source'][key]='wrong'
            with self.subTest(key=key),self.assertRaises(ValueError):audit.verify_manifest(m)
        for m in ({},{'elf_sha256':audit.ELF_SHA,'textures':[]}):
            with self.assertRaises(ValueError):audit.verify_manifest(m)
    def test_unpinned_elf_rejected_before_addressing(self):
        for b in (b'',b'\x7fELF',bytes(9974324)):
            with self.assertRaisesRegex(ValueError,'exact SLPS'):audit.inspect(b)
if __name__=='__main__':unittest.main()
