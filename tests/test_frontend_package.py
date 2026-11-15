"""Frontend producer/source inventory at the real exporter; no game or UI."""
import json
import unittest
import zipfile
import test_package_port as base
port=base.port


class FrontendPackageTests(unittest.TestCase):
    git=base.ExportTests.git
    bind_source=base.ExportTests.bind_source
    call=base.ExportTests.call
    rewrite_archive=base.ExportTests.rewrite_archive

    def setUp(self):
        base.ExportTests.setUp(self)
        base.put(self.project,'native/port_launcher.cpp','#include "at1_launcher_frontend.hpp"\n// invented launcher\n')
        for name in port.FRONTEND_FILES:
            base.put(self.project,name,'// invented frontend source '+name+'\n')
        for name in ('native/port_launcher.cpp',*port.FRONTEND_FILES):
            self.launcher_receipt['source_files'][name]=port.digest(self.project/name)
        base.json_put(self.lb,'launcher-build.json',self.launcher_receipt)

    def test_frontend_source_export_contains_both_bound_units(self):
        self.call(source=True)
        with zipfile.ZipFile(self.destination) as z:
            manifest=json.loads(z.read('package-manifest.json'))
            record=manifest['provenance']['frontend_sources']
            self.assertEqual(set(record),set(port.FRONTEND_FILES))
            for name in port.FRONTEND_FILES:
                self.assertIn(name,z.namelist())
                self.assertEqual(record[name],manifest['files'][name])
        self.assertEqual(port.verify_archive(self.destination)['kind'],'source')

    def test_frontend_player_is_bound_to_actual_launcher_producer(self):
        self.call()
        with zipfile.ZipFile(self.destination) as z:
            manifest=json.loads(z.read('package-manifest.json'))
            for name,record in manifest['provenance']['frontend_sources'].items():
                self.assertEqual(record['sha256'],manifest['provenance']['project_build_inputs']['launcher_sources'][name])
                self.assertNotIn(name,z.namelist())

    def test_frontend_source_missing_header_even_if_manifest_rewritten_refused(self):
        self.call(source=True)
        forged=self.rewrite_archive({port.FRONTEND_FILES[0]:None})
        with self.assertRaisesRegex(ValueError,'required archive inventory missing'):
            port.verify_archive(forged)

    def test_frontend_source_cannot_strip_provenance_and_required_unit(self):
        self.call(source=True)
        forged=self.rewrite_archive({port.FRONTEND_FILES[0]:None},lambda m:m['provenance'].pop('frontend_sources'))
        with self.assertRaisesRegex(ValueError,'frontend archive inventory mismatch'):
            port.verify_archive(forged)

    def test_frontend_launcher_receipt_must_cover_new_units(self):
        self.launcher_receipt['source_files'].pop(port.FRONTEND_FILES[1])
        base.json_put(self.lb,'launcher-build.json',self.launcher_receipt)
        result=self.call(success=False)
        self.assertIn('frontend source inventory incomplete',result['error'])
        self.assertFalse(self.destination.exists())

    def test_frontend_post_build_source_drift_refused(self):
        base.put(self.project,port.FRONTEND_FILES[1],'// changed frontend\n')
        result=self.call(success=False)
        self.assertIn('source binding drift',result['error'])
        self.assertFalse(self.destination.exists())
