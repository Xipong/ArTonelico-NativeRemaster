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

PROJECT = Path(__file__).resolve().parents[2]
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

    def test_atlas_coordinates_image_scale_and_half_open_selection(self):
        result = self.js('''const r=new Core.Recipe(input.text),before=r.exportText();
            const diagram=Core.atlasLayout(r,0);
            const image=Core.atlasLayout(r,0,{width:400,height:240,scale:4});
            const hits=[[0,0],[89.99,27.99],[0,28],[89.99,55.99],[90,0],[0,56],[-1,4],[NaN,0]]
                .map(([x,y])=>Core.atlasHit(image,x,y));
            const f=r.fields(1);f.padding=3;f.align='right';r.setFields(1,f);
            const edited=Core.atlasLayout(r,1);
            const errors=[{width:400,height:241,scale:4},{width:80,height:60,scale:1},
                {width:400,height:240,scale:3}].map(i=>{try{Core.atlasLayout(r,0,i);return false;}catch(e){return true;}});
            return {diagram:[diagram.width,diagram.height,diagram.knownExtent],
                image:[image.width,image.height,image.knownExtent],hits,inner:edited.inner,align:edited.align,
                errors,rects:JSON.parse(r.exportText()).assets[0].text_regions.map(v=>v.rect),
                step:Core.gridStep(8192,4096,1),off:Core.gridStep(8192,4096,0)};''')
        self.assertEqual(result['diagram'], [90,56,False])
        self.assertEqual(result['image'], [100,60,True])
        self.assertEqual(result['hits'], [0,0,1,1,-1,-1,-1,-1])
        self.assertEqual(result['inner'], [3,31,84,22])
        self.assertEqual(result['align'], 'right')
        self.assertTrue(all(result['errors']))
        self.assertEqual(result['rects'], [r['rect'] for r in fixture()['assets'][0]['text_regions']])
        self.assertEqual(result['step'], 64)
        self.assertEqual(result['off'], 0)

    def test_native_target_rejects_parameters_that_its_consumer_cannot_read(self):
        doc=fixture();doc['assets'][0]['style']='menu'
        del doc['assets'][0]['text_regions'][0]['future']
        result=self.js('''const r=new Core.Recipe(input.text);r.setTarget('native');
            const before=r.exportText(),bad=[{font_size:22.5},{minimum_font_size:7},
              {stroke_width:.25},{stroke_width:3.5},{padding:17},{letter_spacing:-5},
              {letter_spacing:17},{render:'Готово 😀'},{render:'a'.repeat(121)},
              {render:'a\\n\\nb'},{render:'a\\nb\\nc\\nd\\ne'}];
            const rejected=bad.map(update=>{try{r.setFields(0,Object.assign(r.fields(0),update));return false;}catch(e){return true;}});
            return {rejected,unchanged:r.exportText()===before,mode:r.consumer(0),target:r.target};''',json.dumps(doc,ensure_ascii=False))
        self.assertTrue(all(result['rejected']))
        self.assertTrue(result['unchanged'])
        self.assertEqual((result['mode'],result['target']),('native','native'))
        # A generic recipe remains editable; choosing Native cannot silently
        # drop unknown fields or pretend that the source binding was proved.
        result=self.js('''const r=new Core.Recipe(input.text),before=r.exportText();
            try{r.setTarget('native');return null;}catch(e){return {text:r.exportText(),target:r.target,message:e.message};}''')
        self.assertEqual(json.loads(result['text']),fixture())
        self.assertEqual(result['target'],'texture')
        self.assertIn('style: menu',result['message'])

    def test_native_preset_inheritance_owns_effects_and_defaults(self):
        doc=fixture();asset=doc['assets'][0];asset['style']='menu';asset['native_preset']='menu-gradient'
        region=asset['text_regions'][0];region.pop('future');region.pop('font_size');region.pop('minimum_font_size')
        asset['text_regions']=asset['text_regions'][:1]
        result=self.js('''const r=new Core.Recipe(input.text),before=r.exportText();
            const bad=[{font_size:22},{font_size:24.5},{stroke_width:1},{fill_rgba:[1,2,3,128]},
                {outline_rgba:[1,2,3,128]},{letter_spacing:0},{render:'a\\nb'}];
            const rejected=bad.map(update=>{try{r.setFields(0,Object.assign(r.fields(0),update));return false;}catch(e){return true;}});
            const unchanged=r.exportText()===before;
            r.setFields(0,Object.assign(r.fields(0),{font_size:22,minimum_font_size:18,padding:0}));
            return {mode:r.consumer(0),rejected,unchanged,fields:r.fields(0),output:r.exportText()};''',json.dumps(doc,ensure_ascii=False))
        self.assertEqual(result['mode'],'gradient')
        self.assertTrue(all(result['rejected']))
        self.assertTrue(result['unchanged'])
        self.assertEqual(json.loads(result['output'])['assets'][0]['native_preset'],'menu-gradient')
        for field in ('stroke_width','fill_rgba','outline_rgba','letter_spacing'):
            self.assertNotIn(field,result['fields'])
        # A region can override the asset preset; integer token semantics
        # must match Python even if JS represents 24.0 and 24 identically.
        region['native_preset']='menu-gradient';asset['native_preset']='unknown-parent'
        self.assertEqual(self.js('return new Core.Recipe(input.text).consumer(0);',json.dumps(doc)), 'gradient')
        region['font_size']=24.0
        self.assertTrue(self.js('try{new Core.Recipe(input.text);return false;}catch(e){return true;}',json.dumps(doc)))

    def test_native_validation_matches_the_actual_package_consumer(self):
        sys.path.insert(0,str(PROJECT/'tools'))
        try:
            import build_native_labels as builder
        finally:
            sys.path.pop(0)
        texts=[];expected=[]
        for preset,updates in [
            (None,{}),(None,{'font_size':18.0}),(None,{'stroke_width':.5,'letter_spacing':-4}),
            (None,{'stroke_width':.25}),(None,{'render':'a\nb\nc\nd'}),
            (None,{'render':'a\nb\nc\nd\ne'}),(None,{'future_field':1}),
            ('menu-gradient',{}),('menu-gradient',{'font_size':22}),
            ('menu-gradient',{'font_size':22,'minimum_font_size':18}),
            ('menu-gradient',{'letter_spacing':0}),('menu-gradient',{'native_layout':'shared-title-left'}),
        ]:
            region=dict(ja='攻撃',ru='Атака',rect=[0,0,90,28],**updates)
            asset=dict(id='caption',style='menu',text_regions=[region])
            if preset:asset['native_preset']=preset
            doc=dict(format='at1-texture-authoring-recipes-v1',assets=[asset]);texts.append(json.dumps(doc))
            try:
                if preset:builder.outline_a_fields(region,{'size':[90,28]},asset)
                else:builder.fields(region,{'size':[90,28]})
                expected.append(True)
            except ValueError:
                expected.append(False)
        actual=self.js('return input.texts.map(text=>{try{new Core.Recipe(text,"native");return true;}catch(e){return false;}});',texts=texts)
        self.assertEqual(actual,expected)

    def test_russian_menu_recipe_opens_in_native_mode_and_roundtrips_an_edit(self):
        text = (PROJECT / 'localization/ru-opening/menu-labels.json').read_text(encoding='utf-8')
        result = self.js('''const recipe = new Core.Recipe(input.text, 'native');
            const modes = recipe.regions.map((_, index) => recipe.consumer(index));
            const unchanged = recipe.exportText() === input.text;
            const fields = recipe.fields(0);
            fields.render = 'Орика';
            recipe.setFields(0, fields);
            const output = recipe.exportText();
            const reloaded = new Core.Recipe(output, 'native');
            return {modes, unchanged, output, reloaded: reloaded.fields(0).render};''', text)
        expected = json.loads(text)
        self.assertEqual(result['modes'], ['gradient'] * sum(len(asset['text_regions']) for asset in expected['assets']))
        self.assertTrue(result['unchanged'])
        self.assertEqual(result['reloaded'], 'Орика')
        expected['assets'][0]['text_regions'][0]['render'] = 'Орика'
        self.assertEqual(json.loads(result['output']), expected)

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
            browser = pw.chromium.launch(headless=True, executable_path=os.environ.get('AT1_TEXTURE_EDITOR_CHROMIUM'))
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

    @unittest.skipUnless(os.environ.get('AT1_TEXTURE_EDITOR_BROWSER') == '1', 'opt in to the isolated Playwright UI smoke')
    def test_browser_atlas_image_grid_selection_and_native_controls(self):
        from io import BytesIO
        from PIL import Image
        from playwright.sync_api import sync_playwright
        owned=Path(os.environ['AGENT_OUT_DIR'])
        def png(width,height):
            out=BytesIO();Image.new('RGBA',(width,height),(30,45,60,255)).save(out,format='PNG');return out.getvalue()
        with sync_playwright() as pw:
            browser=pw.chromium.launch(headless=True,executable_path=os.environ.get('AT1_TEXTURE_EDITOR_CHROMIUM'))
            page=browser.new_page(viewport={'width':1360,'height':1000})
            errors=[];page.on('pageerror',lambda e:errors.append(str(e)))
            page.goto(EDITOR.as_uri())
            page.locator('#file').set_input_files({'name':'atlas.json','mimeType':'application/json','buffer':json.dumps(fixture(),ensure_ascii=False).encode()})
            page.locator('#editor').wait_for(state='visible')
            self.assertIn('полный размер атласа неизвестен',page.locator('#atlas-info').inner_text())
            page.locator('#atlas-scale').select_option('4')
            page.locator('#atlas-file').set_input_files({'name':'master.png','mimeType':'image/png','buffer':png(400,240)})
            page.wait_for_function("document.getElementById('atlas-info').textContent.includes('100×60 source px')")
            self.assertEqual(page.locator('.atlas-region').count(),2)
            page.locator('.atlas-region[data-index="1"]').click()
            self.assertTrue(page.locator('#identity').inner_text().endswith('/ 2'))
            page.locator('.atlas-region[data-index="0"]').focus();page.keyboard.press('Enter')
            self.assertTrue(page.locator('#identity').inner_text().endswith('/ 1'))
            page.locator('#use-padding').check();page.locator('#padding').fill('3')
            self.assertEqual(page.locator('rect.atlas-padding').get_attribute('x'),'3')
            self.assertEqual(page.locator('rect.atlas-padding').get_attribute('width'),'84')
            self.assertEqual(page.locator('#rect').inner_text(),'[0,0,90,28]')
            original_url=page.locator('#atlas image').get_attribute('href')
            page.locator('#atlas-file').set_input_files({'name':'wrong.png','mimeType':'image/png','buffer':png(40,40)})
            page.wait_for_function("document.getElementById('error').textContent.includes('выходят за изображение')")
            self.assertEqual(page.locator('#atlas image').get_attribute('href'),original_url)
            page.locator('#atlas-grid').select_option('0')
            self.assertEqual(page.locator('.atlas-grid').count(),0)
            page.locator('#atlas-grid').select_option('8')
            page.locator('#atlas-title').scroll_into_view_if_needed()
            page.screenshot(path=str(owned/'texture-atlas-editor.png'))
            native=fixture();a=native['assets'][0];a['style']='menu';a['native_preset']='menu-gradient'
            a['text_regions'][0].pop('future')
            for region in a['text_regions']:region.update(font_size=24,minimum_font_size=24)
            page.once('dialog',lambda dialog:dialog.accept())
            page.locator('#file').set_input_files({'name':'native.json','mimeType':'application/json','buffer':json.dumps(native,ensure_ascii=False).encode()})
            page.wait_for_function("document.getElementById('status').textContent.startsWith('native.json')")
            for key in ('stroke_width','fill_rgba','outline_rgba','letter_spacing'):
                self.assertTrue(page.locator('#use-'+key).is_disabled())
            self.assertIn('Preset menu-gradient',page.locator('#consumer-info').inner_text())
            page.locator('#font_size').fill('24.5');self.assertTrue(page.locator('#export').is_disabled())
            page.locator('#font_size').fill('24');self.assertFalse(page.locator('#export').is_disabled())
            self.assertEqual(page.locator('#atlas image').count(),0)
            self.assertEqual(errors,[])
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
