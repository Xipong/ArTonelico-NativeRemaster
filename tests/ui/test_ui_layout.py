"""Authored layout changes reach compiled consumers and reject invalid edits atomically."""
from __future__ import annotations

import copy
import importlib.util
import json
import os
import shlex
import shutil
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('ui_layout', ROOT / 'tools/ui_layout.py')
layout = importlib.util.module_from_spec(spec)
spec.loader.exec_module(layout)


class LayoutAuthoring(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        (self.root / 'config').mkdir()
        (self.root / layout.PROFILE).write_bytes((ROOT / layout.PROFILE).read_bytes())
        self.run_tool('generate')

    def run_tool(self, *args, success=True):
        result = subprocess.run([sys.executable, ROOT / 'tools/ui_layout.py', '--root', self.root, *args],
                                capture_output=True, text=True, timeout=15)
        self.assertEqual(result.returncode, 0 if success else 2, result.stderr)
        return result

    def compiled_profile(self):
        source=self.root/'profile.cpp'
        source.write_text(r'''
#include "at1_ui_layout_data.hpp"
#include <iostream>
int main(){using namespace at1::ui_layout;
 std::cout<<battle_party.extra_inset16<<" "<<battle_party.burst_gap16<<" "
          <<battle_commands.font_px<<" "<<battle_commands.margin_px<<" "<<battle_commands.baseline_px;
}
''')
        return self.compile_and_run(source)

    def rendered_names(self):
        # The real renderer resolves its authored data next to its own header.
        # Relocate that header with the generated edit, keeping other production
        # dependencies unchanged.
        shutil.copyfile(ROOT/'native/at1_battle_names.hpp',self.root/'native/at1_battle_names.hpp')
        source=self.root/'names.cpp'
        source.write_text(r'''
#include "at1_battle_names.hpp"
#include <cassert>
#include <iostream>
struct Glyph {int y=-24;unsigned width=24,height=32;std::vector<std::uint8_t> alpha=std::vector<std::uint8_t>(24*32,255);};
int main(){
 Glyph glyph;at1::native_ui::Canvas canvas;
 assert(at1::battle_names::render(0,[&](char32_t){return &glyph;},canvas));
 for(auto pixel:canvas.rgba)std::cout<<pixel<<" ";
}
''')
        return self.compile_and_run(source)

    def compile_and_run(self, source):
        executable=source.with_suffix('')
        compiler=shlex.split(os.environ.get('CXX','g++'))
        result=subprocess.run([*compiler,'-std=c++20','-O1','-I'+str(self.root/'native'),
                               '-I'+str(ROOT/'native'),'-I'+str(ROOT/'upstream/runtime/core/runtime/include'),
                               str(source),'-o',str(executable)],capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stdout+result.stderr)
        result=subprocess.run([str(executable)],capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stdout+result.stderr)
        return result.stdout

    def test_installed_profile_and_canonical_header_are_current(self):
        layout.check_generated(ROOT)

    def test_party_profile_uses_source_units_and_a_wide_scene_guide(self):
        layout.set_values(self.root, 'battle.party', ['extra_inset_px=6', 'burst_gap_px=4'])
        layout.check_generated(self.root)
        self.assertEqual(list(map(float,self.compiled_profile().split()))[:2],[96,64])
        doc = layout.load(self.root / layout.PROFILE)
        self.assertIn('M 1906.5 0 v 1080', layout.preview_svg(doc, 'battle.party', '16:9'))
        self.assertNotIn('v 1080', layout.preview_svg(doc, 'battle.party', '4:3'))
        layout.set_values(self.root, 'battle.party', ['anchor=authored'])
        self.assertNotIn('v 1080', layout.preview_svg(layout.load(self.root / layout.PROFILE), 'battle.party', '16:9'))

    def test_cli_edits_named_owner_and_build_rejects_stale_output(self):
        command = [sys.executable, str(ROOT / 'tools/ui_layout.py'), '--root', str(self.root)]
        subprocess.run([*command, 'set', 'battle.commands', 'font_px=16', 'baseline_px=17.5'],
                       check=True, capture_output=True, text=True)
        doc = layout.load(self.root / layout.PROFILE)
        self.assertEqual(doc['typography']['battle.commands']['font_px'], 16)
        self.assertEqual(doc['typography']['battle.commands']['baseline_px'], 17.5)
        layout.check_generated(self.root)
        before = (self.root / layout.HEADERS[0]).read_bytes()
        self.assertEqual(list(map(float,self.compiled_profile().split()))[2:],[16,0.5,17.5])
        # A direct JSON edit without generation is an actionable failure,
        # including the same imported gate used by the production builder.
        doc['typography']['battle.commands']['baseline_px'] = 18
        (self.root / layout.PROFILE).write_text(json.dumps(doc))
        build_spec = importlib.util.spec_from_file_location('layout_build', ROOT / 'tools/build_windows.py')
        build = importlib.util.module_from_spec(build_spec)
        build_spec.loader.exec_module(build)
        with self.assertRaisesRegex(ValueError, 'ui_layout.py generate'):
            build.ui_layout_tools().check_generated(self.root)
        self.assertEqual((self.root / layout.HEADERS[0]).read_bytes(), before)
        subprocess.run([*command, 'generate'], check=True, capture_output=True, text=True)
        layout.check_generated(self.root)
    def test_rejected_edit_preserves_profile_and_header(self):
        paths = [self.root / name for name in (layout.PROFILE, *layout.HEADERS)]
        before = [path.read_bytes() for path in paths]
        for identifier, edits in [
                ('battle.commands', ['baseline_px=NaN']),
                ('battle.commands', ['font_px=true']),
                ('battle.commands', ['font_px=14.0']),
                ('battle.commands', ['font_px=' + '9' * 500]),
                ('battle.commands', ['margin_px=0.1']),
                ('battle.names', ['tracking_px=-1']),
                ('field.encounter', ['anchor=unknown']),
                ('field.encounter', ['offset_x=1', 'offset_x=2']),
                ('battle.headings', ['bottom_y=0']),
                ('battle.headings', ['bottom_x=20']),
                ('battle.commands', ['source_slot=120']),
                ('battle.party', ['offset_x=20']),
                ('battle.party', ['burst_gap_px=2.25']),
                ('battle.party', ['anchor=center'])]:
            with self.subTest(identifier=identifier, edits=edits):
                self.run_tool('set', identifier, *edits, success=False)
            self.assertEqual([path.read_bytes() for path in paths], before)

    def test_schema_rejects_unknown_and_duplicate_keys(self):
        path = self.root / layout.PROFILE
        doc = json.loads(path.read_bytes())
        doc['placements']['field.encounter']['source_rect'] = [0, 0, 10, 10]
        path.write_text(json.dumps(doc))
        self.assertIn('expected exactly', self.run_tool('validate', success=False).stderr)
        path.write_text('{"format":"at1-ui-layout-v1","format":"at1-ui-layout-v1"}')
        self.assertIn('duplicate', self.run_tool('validate', success=False).stderr)

    def test_name_typography_edit_changes_rendered_pixels(self):
        default=self.rendered_names()
        layout.set_values(self.root, 'battle.names', ['font_px=14'])
        self.assertNotEqual(self.rendered_names(),default)
        layout.set_values(self.root, 'battle.names', ['font_px=13'])
        self.assertEqual(self.rendered_names(),default)

    def test_preview_records_aspect_and_authored_geometry(self):
        doc = layout.load(self.root / layout.PROFILE)
        for aspect, translation in [('4:3', 0), ('16:10', 288), ('16:9', 480), ('21:9', 1080)]:
            with self.subTest(aspect=aspect):
                svg = layout.preview_svg(doc, 'field.encounter', aspect)
                ET.fromstring(svg)
                self.assertIn(f'x={translation}+2.25u', svg)
        edited = copy.deepcopy(doc)
        edited['placements']['field.encounter'].update(anchor='left', offset_x=24, offset_y=12)
        self.assertIn('x=24+2.25u; y=12+', layout.preview_svg(edited, 'field.encounter', '16:9'))
        for identifier in layout.FIELDS:
            svg = layout.preview_svg(doc, identifier, '16:9')
            self.assertIn(identifier, ET.fromstring(svg).get('aria-label'))


if __name__ == '__main__':
    unittest.main()
