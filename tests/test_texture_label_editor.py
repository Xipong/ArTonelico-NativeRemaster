"""Focused offline editor checks. Node executes the HTML's actual pure JS core.

Run under agent-storage. Optional real-recipe and isolated-browser checks use
AT1_TEXTURE_EDITOR_RECIPE and AT1_TEXTURE_EDITOR_BROWSER=1 respectively.
No original assets are checked in; no server or user browser is used.
"""
from copy import deepcopy
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import unittest

PROJECT = Path(__file__).resolve().parents[1]
EDITOR = PROJECT / 'tools/texture_label_editor.html'
NODE = shutil.which('node')
NODE_RUNNER = r'''
const fs = require('node:fs'), vm = require('node:vm');
const input = JSON.parse(fs.readFileSync(0, 'utf8'));
vm.runInThisContext(input.core, {filename:'texture_label_editor.html#recipe-core'});
const result = new Function('Core', 'input', input.action)(TextureLabelEditorCore, input);
process.stdout.write(JSON.stringify(result));
'''


def fixture():
    return {
        'format': 'at1-texture-authoring-recipes-v1',
        'binding': {'root': 2355, 'member': 15, 'sha': 'unchanged', 'flag': None},
        'future_root': {'arbitrary': ['日本語', False]},
        'assets': [{
            'id': 'r2355-m15', 'style': 'ring', 'scale': 4,
            'source_subdir': 'ui-inventory',
            'source': {'root_ordinal': 2355, 'member_name': 'AT_RING_MOJI.tm2'},
            'future_asset': {'x': 7},
            'text_regions': [
                {'ja': '攻撃', 'ru': 'Атака', 'rect': [0, 0, 90, 28],
                 'font_size': 22, 'minimum_font_size': 16,
                 'future': {'nested': [True, 42, 'Не менять']},
                 'ui_form_note': 'source-bound context'},
                {'ja': '詩の変更', 'ru': 'Сменить песню', 'render': 'Сменить',
                 'rect': [0, 28, 90, 28], 'font_size': 22},
            ],
        }],
    }


@unittest.skipUnless(NODE, 'Node is needed to exercise the actual embedded JS')
class TextureLabelEditor(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        html = EDITOR.read_text(encoding='utf-8')
        cls.core = re.search(r'<script id="recipe-core">(.*?)</script>', html, re.S).group(1)

    def js(self, action, text=None, **extra):
        payload = dict(core=self.core, action=action,
                       text=text if text is not None else json.dumps(fixture(), ensure_ascii=False), **extra)
        p = subprocess.run([NODE, '-e', NODE_RUNNER], input=json.dumps(payload),
                           text=True, capture_output=True, check=True, timeout=30)
        return json.loads(p.stdout)

    def test_noop_is_byte_exact_and_no_optional_defaults_appear(self):
        text = json.dumps(fixture(), ensure_ascii=False, indent=2) + '\n'
        result = self.js('''const r = new Core.Recipe(input.text);
            r.setFields(0,r.fields(0));
            return {text:r.exportText(),dirty:r.edits.size};''', text)
        self.assertEqual(result, dict(text=text, dirty=0))

    def test_edit_export_reload_preserves_every_unrelated_value(self):
        original = fixture()
        result = self.js('''const r = new Core.Recipe(input.text), f = r.fields(0);
            Object.assign(f,{ru:'Полный перевод',render:'Удар',font_size:21,
                minimum_font_size:15,stroke_width:0.5,fill_rgba:[1,2,3,128],
                outline_rgba:[254,255,0,64],align:'center',padding:2,letter_spacing:1});
            r.setFields(0,f);
            const output=r.exportText(), again=new Core.Recipe(output);
            return {output,fields:again.fields(0),dirty:r.edits.size};''')
        expected = deepcopy(original)
        expected['assets'][0]['text_regions'][0].update(result['fields'])
        self.assertEqual(json.loads(result['output']), expected)
        self.assertEqual(result['dirty'], 1)
        self.assertNotIn('padding', json.loads(result['output'])['assets'][0]['text_regions'][1])

    def test_explicit_optional_removal_reset_and_multiple_regions(self):
        result = self.js('''const r=new Core.Recipe(input.text), f=r.fields(1);
            delete f.render; f.ru='Смена песни';r.setFields(1,f);
            const g=r.fields(0);g.ru='Удар';r.setFields(0,g);
            const edited=r.exportText();r.reset(1);r.reset(0);
            return {edited,reset:r.exportText(),dirty:r.edits.size};''')
        doc = json.loads(result['edited'])
        self.assertEqual(doc['assets'][0]['text_regions'][0]['ru'], 'Удар')
        self.assertNotIn('render', doc['assets'][0]['text_regions'][1])
        self.assertEqual(json.loads(result['reset']), fixture())
        self.assertEqual(result['dirty'], 0)

    def test_unknown_tokens_survive_large_numbers_prototype_keys_and_markup(self):
        text = json.dumps(fixture(), ensure_ascii=False)
        text = text.replace('"future": {', '"large":9007199254740993123456789,"huge":1e999,"precise":0.123456789012345678901,"__proto__":{"retained":true},"future": {', 1)
        result = self.js('''const r=new Core.Recipe(input.text), f=r.fields(0);
            f.ru='<img src=x onerror=alert(1)> & "текст"';r.setFields(0,f);
            const output=r.exportText();new Core.Recipe(output);return output;''', text)
        for raw in ['9007199254740993123456789', '1e999', '0.123456789012345678901', '"__proto__":{"retained":true}']:
            self.assertIn(raw, result)
        self.assertEqual(json.loads(result)['assets'][0]['text_regions'][0]['ja'], '攻撃')

    def test_invalid_numbers_controls_and_immutable_updates_are_atomic(self):
        result = self.js('''const r=new Core.Recipe(input.text), original=r.exportText(), errors=[];
            const bad=[{font_size:Infinity},{font_size:0},{font_size:Number.MAX_SAFE_INTEGER+1},
              {minimum_font_size:23},{stroke_width:-1},{padding:14},{padding:0.5},
              {letter_spacing:1.1},{letter_spacing:Number.MAX_SAFE_INTEGER+1},{fill_rgba:[0,0,0,129]},
              {outline_rgba:[256,0,0,128]},{outline_rgba:[0,0,0]},
              {padding:true},{letter_spacing:false},{fill_rgba:[true,0,0,128]},{font_size:true},
              {align:'middle'},{ja:'x'},{rect:[0,0,1,1]},{ru:''},{render:''},
              {ru:'x'.repeat(4097)}, {ru:String.fromCharCode(10).repeat(65)+'x'},
              {ru:String.fromCharCode(0xd800)},{ru:String.fromCharCode(0xdc00)}];
            // All forbidden C0/C1 controls, including TAB/CR; LF is allowed.
            for(let code=0;code<160;code++)
                if((code<32 && code!==10) || code>=127)
                    bad.push({ru:'bad'+String.fromCharCode(code)+'text'});
            for (const update of bad) {
                try{r.setFields(0,Object.assign(r.fields(0),update));errors.push(false);}
                catch(e){errors.push(true);}
            }
            for(const text of ['NaN','Infinity','1e999','0x10','', '3,5']) {
                try{Core.parseNumeric(text,'n',0,512);errors.push(false);}
                catch(e){errors.push(true);}
            }
            return {allRejected:errors.every(Boolean), unchanged:r.exportText()===original};''')
        self.assertEqual(result, dict(allRejected=True, unchanged=True))

    def test_multiline_text_and_signed_integer_tracking_are_valid(self):
        result = self.js('''const r=new Core.Recipe(input.text), f=r.fields(0);
            f.ru='Две\\nстроки 😀';f.letter_spacing=-1;r.setFields(0,f);
            return new Core.Recipe(r.exportText()).fields(0);''')
        self.assertEqual(result['ru'], 'Две\nстроки 😀')
        self.assertEqual(result['letter_spacing'], -1)

    def test_fractional_sizes_and_no_arbitrary_typography_ceiling(self):
        result = self.js('''const r=new Core.Recipe(input.text),f=r.fields(0);
            Object.assign(f,{font_size:512.25,minimum_font_size:12.5,stroke_width:64.5,letter_spacing:-513});
            r.setFields(0,f);return new Core.Recipe(r.exportText()).fields(0);''')
        for key, expected in [('font_size',512.25),('minimum_font_size',12.5),('stroke_width',64.5),('letter_spacing',-513)]:
            self.assertEqual(result[key], expected)

    def test_parser_rejects_ambiguous_malformed_and_wrong_documents(self):
        result = self.js('''const bad=['{}','[]','{"assets":[],"assets":[]}',
            input.text+'x',input.text.replace('"ru":','"ru": null, "ru":'),
            input.text.replace('"scale": 4','"scale": 3'),
            input.text.replace('"rect": [0, 0, 90, 28]','"rect": [0, 0, 0, 28]'),
            input.text.replace('"ru": "Атака"','"ru": "\\\\q"')];
            return bad.map(text=>{try{new Core.Recipe(text);return false;}catch(e){return true;}});''')
        self.assertTrue(all(result))

    def test_python_integer_contract_rejects_float_spelling(self):
        doc = fixture()
        doc['assets'][0]['text_regions'][0].update(padding=1,letter_spacing=0,fill_rgba=[0,0,0,128])
        text = json.dumps(doc,ensure_ascii=False)
        result = self.js('''const cases=[input.text.replace('"padding": 1','"padding": 1.0'),
            input.text.replace('"letter_spacing": 0','"letter_spacing": 0e0'),
            input.text.replace('"fill_rgba": [0, 0, 0, 128]','"fill_rgba": [0.0, 0, 0, 128]'),
            input.text.replace('"rect": [0, 0, 90, 28]','"rect": [0.0, 0, 90, 28]'),
            input.text.replace('"scale": 4','"scale": 4.0')];
            return cases.map(s=>{try{new Core.Recipe(s);return false;}catch(e){return true;}});''',text)
        self.assertTrue(all(result))

    @unittest.skipUnless(os.environ.get('AT1_TEXTURE_EDITOR_RECIPE'), 'set the private real-recipe path')
    def test_production_recipe_roundtrip_preserves_all_other_data(self):
        path = Path(os.environ['AT1_TEXTURE_EDITOR_RECIPE'])
        text = path.read_text(encoding='utf-8')
        original = json.loads(text)
        result = self.js('''const r=new Core.Recipe(input.text),f=r.fields(0);
            f.ru='Удар';r.setFields(0,f);const output=r.exportText();
            return {output,count:new Core.Recipe(output).regions.length};''', text)
        expected = deepcopy(original)
        expected['assets'][0]['text_regions'][0]['ru'] = 'Удар'
        self.assertEqual(json.loads(result['output']), expected)
        self.assertEqual(result['count'], sum(len(a['text_regions']) for a in original['assets']))
        # Output exists only in the owned run, available to the real builder.
        out = Path(os.environ['AGENT_OUT_DIR']) / 'editor-roundtrip-recipes.json'
        out.write_text(result['output'], encoding='utf-8')

    @unittest.skipUnless(os.environ.get('AT1_TEXTURE_EDITOR_BROWSER') == '1', 'opt in to the isolated Playwright UI smoke')
    def test_browser_file_api_edit_error_download_and_readonly_context(self):
        from playwright.sync_api import sync_playwright
        owned = Path(os.environ['AGENT_OUT_DIR'])
        actual = os.environ.get('AT1_TEXTURE_EDITOR_RECIPE')
        original = json.loads(Path(actual).read_text()) if actual else fixture()
        payload = Path(actual).read_bytes() if actual else json.dumps(original, ensure_ascii=False).encode()
        with sync_playwright() as pw:
            browser = pw.chromium.launch(headless=True)
            context = browser.new_context(accept_downloads=True, viewport={'width': 1360, 'height': 1000})
            page = context.new_page()
            errors, network = [], []
            page.on('pageerror', lambda e: errors.append(str(e)))
            page.on('request', lambda r: network.append(r.url) if r.url.startswith(('http:', 'https:')) else None)
            page.goto(EDITOR.as_uri())
            self.assertTrue(page.locator('#export').is_disabled())
            page.locator('#file').set_input_files({'name':'recipes.json','mimeType':'application/json','buffer':payload})
            page.locator('#editor').wait_for(state='visible')
            page.locator('#search').fill('攻撃')
            self.assertEqual(page.locator('.region').count(), 1)
            page.locator('#ru').fill('Удар')
            page.locator('#use-render').check()
            page.locator('#render').fill('Удар')
            page.locator('#font_size').fill('1e999')
            self.assertTrue(page.locator('#export').is_disabled())
            self.assertIn('Правки ещё не применены', page.locator('#error').inner_text())
            page.locator('#font_size').fill('22')
            self.assertFalse(page.locator('#export').is_disabled())
            page.locator('#use-padding').check()
            page.locator('#padding').fill('2')
            page.locator('#use-align').check()
            page.locator('#align').select_option('center')
            page.locator('#use-letter_spacing').check()
            page.locator('#letter_spacing').fill('1')
            page.locator('#use-stroke_width').check()
            for key, color in [('fill_rgba', [81,81,120,128]), ('outline_rgba', [255,255,255,88])]:
                page.locator('#use-' + key).check()
                for i, value in enumerate(color):
                    page.locator(f'#{key}-{i}').fill(str(value))
            self.assertEqual(page.locator('#ja').inner_text(), original['assets'][0]['text_regions'][0]['ja'])
            with page.expect_download() as download:
                page.locator('#export').click()
            exported = owned / 'browser-export.json'
            download.value.save_as(exported)
            expected = deepcopy(original)
            expected['assets'][0]['text_regions'][0].update(ru='Удар',render='Удар',font_size=22,padding=2,align='center',letter_spacing=1,stroke_width=1,fill_rgba=[81,81,120,128],outline_rgba=[255,255,255,88])
            self.assertEqual(json.loads(exported.read_text()), expected)
            page.locator('#search').fill('')
            page.screenshot(path=str(owned / 'texture-label-editor.png'), full_page=True)
            # A hostile visible string must be rendered literally, never as HTML.
            page.locator('#ru').fill('<img src=x onerror=alert(1)>')
            page.locator('#use-render').uncheck()
            self.assertEqual(page.locator('#list img').count(), 0)
            self.assertIn('<img src=x', page.locator('.region strong').first.inner_text())
            page.locator('#file').set_input_files({'name':'bad.json','mimeType':'application/json','buffer':b'{bad'})
            # The pending-change confirmation is cancelled by Playwright by default.
            self.assertIn('Удар', page.locator('#render').input_value())
            page.once('dialog', lambda dialog: dialog.accept())
            page.locator('#file').set_input_files({'name':'bad.json','mimeType':'application/json','buffer':b'{bad'})
            page.wait_for_function("document.getElementById('error').textContent.includes('Не удалось открыть')")
            self.assertEqual(page.locator('#ru').input_value(), '<img src=x onerror=alert(1)>')
            # Reload the actual downloaded JSON through File API as well.
            page.once('dialog', lambda dialog: dialog.accept())
            page.locator('#file').set_input_files(str(exported))
            page.wait_for_function("document.getElementById('status').textContent.includes('browser-export.json')")
            self.assertEqual(page.locator('#ru').input_value(), 'Удар')
            self.assertTrue(page.locator('#use-fill_rgba').is_checked())
            self.assertEqual(errors, [])
            self.assertEqual(network, [])
            context.close()
            browser.close()

    @unittest.skipUnless(os.environ.get('AT1_TEXTURE_EDITOR_BUILD') == '1', 'opt in to the real private builder handoff')
    def test_real_builder_consumes_exported_browser_recipe(self):
        source = Path(os.environ['AT1_TEXTURE_EDITOR_SOURCE'])
        base = Path(os.environ['AT1_TEXTURE_EDITOR_RECIPE']).parent
        owned = Path(os.environ['AGENT_OUT_DIR'])
        exported = owned / 'browser-export.json'
        self.assertTrue(exported.is_file(), 'enable AT1_TEXTURE_EDITOR_BROWSER=1 for the actual File API download')
        process = subprocess.run([sys.executable, str(PROJECT/'tools/build_texture_localization.py'),
                        '--source-dir', str(source), '--recipes', str(exported),
                        '--key-witness', str(base/'source-key-witness.json'),
                        '--font', str(base/'Bahnschrift-Condensed700.ttf'),
                        '--output', str(owned/'editor-build')],
                       capture_output=True, text=True, timeout=240)
        self.assertEqual(process.returncode, 0, process.stdout + process.stderr)
        report = json.loads((owned/'editor-build/validation.json').read_text())
        recipe = json.loads(exported.read_text())
        self.assertEqual(report['assets'], len(recipe['assets']))
        self.assertEqual(report['translated_regions'], sum(len(a['text_regions']) for a in recipe['assets']))
        self.assertFalse(report['actual_gpu_or_game_run'])
        self.assertTrue(all(c['master_nontext_preserved_exact'] for c in report['checks']))
        first = report['checks'][0]['textfit'][0]
        expected = recipe['assets'][0]['text_regions'][0]
        for field in ['ru','stroke_width','fill_rgba','outline_rgba','align','padding','letter_spacing']:
            self.assertEqual(first[field], expected[field])
        self.assertEqual(first['rendered_ru'], expected['render'])
        self.assertGreaterEqual(first['native_font_px'], expected['minimum_font_size'])
        self.assertTrue(all(r['fits'] and r['raster_within_padding'] for c in report['checks'] for r in c['textfit']))


if __name__ == '__main__':
    unittest.main()
