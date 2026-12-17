"""Import, edit, validate and export the offline label editor's files in Chromium."""
from copy import deepcopy
import json
import os
from pathlib import Path
import subprocess
import sys
import unittest
import tempfile

PROJECT = Path(__file__).resolve().parents[2]
EDITOR = PROJECT / 'tools/texture_label_editor.html'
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



@unittest.skipUnless(os.environ.get('AT1_TEXTURE_EDITOR_BROWSER') == '1',
                     'set AT1_TEXTURE_EDITOR_BROWSER=1 for Chromium')
class TextureLabelEditor(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.out = Path(temporary.name)

    def test_shipped_menu_recipe_preserves_other_regions_and_source(self):
        from playwright.sync_api import sync_playwright
        source = PROJECT / 'localization/ru-opening/menu-labels.json'
        original = source.read_bytes()
        expected = json.loads(original)
        with sync_playwright() as pw:
            browser = pw.chromium.launch(executable_path=os.environ.get('AT1_TEXTURE_EDITOR_CHROMIUM'))
            page = browser.new_page(accept_downloads=True)
            page.goto(EDITOR.as_uri())
            page.locator('#file').set_input_files(str(source))
            page.locator('#editor').wait_for(state='visible')
            with page.expect_download() as download:
                page.locator('#export').click()
            unchanged = self.out / 'original.json'
            download.value.save_as(unchanged)
            self.assertEqual(unchanged.read_bytes(), original)
            page.locator('#use-render').check()
            page.locator('#render').fill('Орика')
            with page.expect_download() as download:
                page.locator('#export').click()
            edited = self.out / 'edited.json'
            download.value.save_as(edited)
            expected['assets'][0]['text_regions'][0]['render'] = 'Орика'
            self.assertEqual(json.loads(edited.read_bytes()), expected)
            self.assertEqual(source.read_bytes(), original)
            browser.close()

    def test_shipped_item_page_layout_stays_bound_on_edit(self):
        from playwright.sync_api import sync_playwright
        source = PROJECT / 'localization/ru-opening/menu-labels.json'
        expected = json.loads(source.read_text())
        asset_index, region_index = next((ai, ri) for ai, asset in enumerate(expected['assets'])
            for ri, region in enumerate(asset['text_regions']) if region.get('native_layout') == 'item-page-left')
        region = expected['assets'][asset_index]['text_regions'][region_index]
        with sync_playwright() as pw:
            browser = pw.chromium.launch(executable_path=os.environ.get('AT1_TEXTURE_EDITOR_CHROMIUM'))
            page = browser.new_page(accept_downloads=True)
            page.goto(EDITOR.as_uri())
            page.locator('#file').set_input_files(str(source))
            # Wait for either outcome so schema failures report the actual message.
            page.locator('#editor').or_(page.locator('#error')).filter(visible=True).wait_for()
            self.assertTrue(page.locator('#editor').is_visible(), page.locator('#error').text_content())
            page.locator('#search').fill(region['ru'])
            page.locator('.region').filter(has_text=region['ja']).click()
            self.assertEqual(page.locator('#align').input_value(), 'right')
            page.locator('#align').select_option('left')
            self.assertTrue(page.locator('#export').is_disabled())
            page.locator('#error').filter(has_text='item-page-left: требуется align: right').wait_for()
            page.locator('#align').select_option('right')
            page.locator('#ru').fill('Лист')
            with page.expect_download() as download:
                page.locator('#export').click()
            exported = self.out / 'item-page.json'
            download.value.save_as(exported)
            region['ru'] = 'Лист'
            self.assertEqual(json.loads(exported.read_text()), expected)
            page.locator('#file').set_input_files(str(exported))
            page.locator('#status').filter(has_text='item-page.json').wait_for()
            page.locator('#search').fill('Лист')
            page.locator('.region').filter(has_text=region['ja']).click()
            for field, rejected, error in (
                ('native_layout', 'unknown-layout', 'Неизвестный native_layout'),
                ('align', 'center', 'item-page-left: требуется align: right'),
            ):
                with self.subTest(field=field):
                    bad = deepcopy(expected)
                    bad['assets'][asset_index]['text_regions'][region_index][field] = rejected
                    page.locator('#file').set_input_files({'name': 'bad.json', 'mimeType': 'application/json',
                                                          'buffer': json.dumps(bad).encode()})
                    page.locator('#error').filter(has_text=error).wait_for()
                    self.assertEqual(page.locator('#ru').input_value(), 'Лист')
            browser.close()

    def test_browser_file_api_edit_error_download_and_readonly_context(self):
        from playwright.sync_api import sync_playwright
        owned = self.out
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
            if os.getenv('AT1_TEXTURE_EDITOR_BUILD') == '1':
                self.check_builder(exported)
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
            page.locator('#error').filter(has_text='Не удалось открыть').wait_for()
            self.assertEqual(page.locator('#ru').input_value(), '<img src=x onerror=alert(1)>')
            # Reload the actual downloaded JSON through File API as well.
            page.once('dialog', lambda dialog: dialog.accept())
            page.locator('#file').set_input_files(str(exported))
            page.locator('#status').filter(has_text='browser-export.json').wait_for()
            self.assertEqual(page.locator('#ru').input_value(), 'Удар')
            self.assertTrue(page.locator('#use-fill_rgba').is_checked())
            self.assertEqual(errors, [])
            self.assertEqual(network, [])
            context.close()
            browser.close()

    def test_browser_atlas_image_grid_selection_and_native_controls(self):
        from io import BytesIO
        from PIL import Image
        from playwright.sync_api import sync_playwright
        owned=self.out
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
            page.locator('#atlas-info').filter(has_text='100×60 source px').wait_for()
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
            page.locator('#error').filter(has_text='выходят за изображение').wait_for()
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
            page.locator('#status').filter(has_text='native.json').wait_for()
            self.assertEqual(page.locator('#consumer').count(), 0)
            for key in ('stroke_width','fill_rgba','outline_rgba','letter_spacing'):
                self.assertTrue(page.locator('#use-'+key).is_disabled())
            self.assertIn('Preset menu-gradient',page.locator('#consumer-info').inner_text())
            page.locator('#font_size').fill('24.5');self.assertTrue(page.locator('#export').is_disabled())
            page.locator('#font_size').fill('24');self.assertFalse(page.locator('#export').is_disabled())
            page.locator('#ru').fill('Две\nстроки')
            self.assertTrue(page.locator('#export').is_disabled())
            page.locator('#use-render').check()
            page.locator('#render').fill('Одна строка')
            self.assertFalse(page.locator('#export').is_disabled())
            self.assertEqual(page.locator('#atlas image').count(),0)
            self.assertEqual(errors,[])
            browser.close()

    def check_builder(self, exported):
        source = Path(os.environ['AT1_TEXTURE_EDITOR_SOURCE'])
        base = Path(os.environ['AT1_TEXTURE_EDITOR_RECIPE']).parent
        owned = self.out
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
