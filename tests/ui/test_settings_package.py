"""Canonical settings-owner export seam, existing invented exporter fixtures only.
Optional --package-tool PATH exercises a disposable parent patch, not production GREEN.
"""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import argparse
import importlib.util
import json
import unittest
import zipfile
import test_package_port as base

parser=argparse.ArgumentParser()
parser.add_argument('--package-tool',type=Path)
args,rest=parser.parse_known_args()
if args.package_tool:
    spec=importlib.util.spec_from_file_location('settings_package_overlay',args.package_tool)
    overlay=importlib.util.module_from_spec(spec);spec.loader.exec_module(overlay)
    base.port=overlay
    base.PROJECT=args.package_tool.resolve().parents[1]
port=base.port

class SettingsPackageTests(unittest.TestCase):
    git=base.ExportTests.git
    bind_source=base.ExportTests.bind_source
    call=base.ExportTests.call
    rewrite_archive=base.ExportTests.rewrite_archive
    rebind_runtime_receipt=base.ExportTests.rebind_runtime_receipt
    hd_stamp=base.ExportTests.hd_stamp
    def setUp(self):
        base.ExportTests.setUp(self)
    def test_source_contains_only_canonical_owner(self):
        self.call(source=True)
        with zipfile.ZipFile(self.destination) as z:
            self.assertIn('native/at1_player_settings.hpp',z.namelist())
            self.assertNotIn('upstream/runtime/host/at1_player_settings.hpp',z.namelist())
            self.assertIn('upstream/runtime/host/settings.hpp',z.namelist())
            self.assertIn('upstream/runtime/host/quickmenu.hpp',z.namelist())
        self.assertEqual(port.verify_archive(self.destination)['kind'],'source')
    def test_embedded_player_must_bind_shared_owner(self):
        self.native_receipt['entrypoint_source_files'].pop('native/at1_player_settings.hpp')
        base.json_put(self.nb,'build-receipt.json',self.native_receipt)
        self.assertIn('public startup source inventory incomplete',self.call(success=False)['error'])
    def test_retired_runtime_copy_refused(self):
        base.put(self.runtime,'host/at1_player_settings.hpp','// changed mirror\n')
        self.rebind_runtime_receipt()
        self.assertIn('retired native runtime mirror in source binding',self.call(success=False)['error'])
    def test_source_cannot_drop_owner_even_with_manifest_rewritten(self):
        self.call(source=True)
        forged=self.rewrite_archive({'native/at1_player_settings.hpp':None})
        with self.assertRaisesRegex(ValueError,'required archive inventory missing'):
            port.verify_archive(forged)
    def test_source_cannot_strip_provenance_and_owner(self):
        self.call(source=True)
        def alter(m):m['provenance']['canonical_native_sources'].pop('native/at1_player_settings.hpp')
        forged=self.rewrite_archive({'native/at1_player_settings.hpp':None},alter)
        with self.assertRaisesRegex(ValueError,'archive complete native source inventory mismatch'):
            port.verify_archive(forged)

if __name__=='__main__':
    unittest.main(argv=[sys.argv[0],*rest])
