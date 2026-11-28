"""Real SOURCE exporter and reader, with invented authored-only campaign rows."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import json
import zipfile

import pytest
import test_package_port as fixtures

sys.path.insert(0, str(fixtures.PROJECT / 'tools'))


def test_source_accepts_only_the_paired_authored_campaign_targets():
    case = fixtures.ExportTests('runTest')
    try:
        case.setUp()
        port = fixtures.port
        from compile_campaign_targets import story

        story_name = 'localization/ru-campaign/story.targets.json'
        ui_name = 'localization/ru-campaign/ui.targets.json'
        guide = 'localization/ru-campaign/README.md'
        compiler = 'tools/compile_campaign_targets.py'
        story_id = 'Event/0.evd:dialogue/0'
        story_doc = {'format': 'at1-campaign-story-targets-v1', 'binding': story.BINDING,
                     'targets': {story_id: {'source_sha256': 'a' * 64, 'parts': {'0': 'Пример'}}}}
        ui_doc = {'format': 'at1-campaign-ui-targets-v1', 'elf_sha256': story.BINDING['elf_sha256'],
                  'targets': {'SLPS_256.04:ui/cstr/00000004': {'source_sha256': 'b' * 64, 'parts': ['Меню']}},
                  'observed_literals': {'equipment.remove': {
                      'candidates': [{'source_sha256': 'c' * 64, 'source_size': 11}],
                      'parts': ['Снять']}}}
        for name in (compiler, 'tools/compile_native_text_overlay.py', 'tools/compile_native_ui_text.py'):
            target = case.project / name
            if not target.exists():
                fixtures.put(case.project, name, (fixtures.PROJECT / name).read_bytes())
        fixtures.put(case.project, guide, 'Contributor instructions')
        fixtures.json_put(case.project, story_name, story_doc)
        # The shared seed is complete; this negative case owns the omission.
        (case.project / ui_name).unlink()
        case.refused('campaign SOURCE requires both', source=True)
        fixtures.json_put(case.project, ui_name, ui_doc)
        near = 'localization/ru-campaign/story.targets-copy.json'
        fixtures.put(case.project, near, b'{"original": "never export"}')
        result = case.call(source=True)
        assert result['membership_crc_sha256_verified']
        with zipfile.ZipFile(case.destination) as archive:
            assert {story_name, ui_name, guide, compiler} <= set(archive.namelist())
            assert near not in archive.namelist()
            assert json.loads(archive.read(story_name)) == story_doc
            assert json.loads(archive.read(ui_name)) == ui_doc
        assert port.verify_archive(case.destination)['sha256'] == result['sha256']

        # The test helper recomputes membership, sizes and hashes before readback.
        # Only the SOURCE content policy can reject these consistently rehashed ZIPs.
        for name in (near, 'Localization/ru-campaign/original.json', 'localization/ru-campaign/story.at1ru'):
            with pytest.raises(ValueError, match='non-source archive member'):
                port.verify_archive(case.rewrite_archive({name: b'invented'}))
        with pytest.raises(ValueError, match='campaign SOURCE requires both'):
            port.verify_archive(case.rewrite_archive({ui_name: None}))
        story_doc['targets'][story_id]['source_hex'] = 'abcd'
        payload = json.dumps(story_doc).encode()
        with pytest.raises(ValueError, match='invalid schema: ' + story_id):
            port.verify_archive(case.rewrite_archive({story_name: payload}))
        case.destination.unlink()
        fixtures.put(case.project, story_name, payload)
        case.refused('invalid schema: ' + story_id, source=True)
    finally:
        case.doCleanups()
