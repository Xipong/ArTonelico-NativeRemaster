"""Canonical settings-owner export seam, existing invented exporter fixtures only.
Optional --package-tool PATH exercises a disposable parent patch, not production GREEN.
"""
import argparse
import importlib.util
import json
from pathlib import Path
import sys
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
    def setUp(self):
        base.ExportTests.setUp(self)
        base.put(self.project,'native/port_launcher.cpp','#include "at1_player_settings.hpp"\n')
        for root,name in ((self.project,'native/at1_player_settings.hpp'),(self.runtime,'host/at1_player_settings.hpp')):
            base.put(root,name,'// invented shared canonical settings owner\n')
        for name in ('host/settings.hpp','host/quickmenu.hpp'):
            base.put(self.runtime,name,'// invented menu consumer\n')
        sha=port.digest(self.project/'native/at1_player_settings.hpp')
        self.native_receipt['canonical_native_sources']={'native/at1_player_settings.hpp':sha}
        self.rebind_runtime_receipt()
        for name in ('native/port_launcher.cpp','native/at1_player_settings.hpp'):
            self.launcher_receipt['source_files'][name]=port.digest(self.project/name)
        base.json_put(self.lb,'launcher-build.json',self.launcher_receipt)
    def test_source_contains_equal_canonical_and_staged_owner(self):
        self.call(source=True)
        with zipfile.ZipFile(self.destination) as z:
            self.assertEqual(z.read('native/at1_player_settings.hpp'),z.read('upstream/runtime/host/at1_player_settings.hpp'))
            self.assertIn('upstream/runtime/host/settings.hpp',z.namelist())
            self.assertIn('upstream/runtime/host/quickmenu.hpp',z.namelist())
        self.assertEqual(port.verify_archive(self.destination)['kind'],'source')
    def test_player_launcher_must_bind_shared_owner(self):
        self.launcher_receipt['source_files'].pop('native/at1_player_settings.hpp')
        base.json_put(self.lb,'launcher-build.json',self.launcher_receipt)
        self.assertIn('in-game settings producer/source inventory mismatch',self.call(success=False)['error'])
    def test_runtime_mirror_drift_refused(self):
        base.put(self.runtime,'host/at1_player_settings.hpp','// changed mirror\n')
        self.rebind_runtime_receipt()
        self.assertIn('canonical native/runtime source mismatch',self.call(success=False)['error'])
    def test_source_cannot_drop_owner_even_with_manifest_rewritten(self):
        self.call(source=True)
        forged=self.rewrite_archive({'native/at1_player_settings.hpp':None})
        with self.assertRaisesRegex(ValueError,'required archive inventory missing'):
            port.verify_archive(forged)
    def test_source_cannot_strip_provenance_and_owner(self):
        self.call(source=True)
        def alter(m):m['provenance']['canonical_native_sources'].pop('native/at1_player_settings.hpp')
        forged=self.rewrite_archive({'native/at1_player_settings.hpp':None},alter)
        with self.assertRaisesRegex(ValueError,'in-game settings canonical/runtime inventory mismatch'):
            port.verify_archive(forged)

if __name__=='__main__':
    unittest.main(argv=[sys.argv[0],*rest])
