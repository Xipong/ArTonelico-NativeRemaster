"""Tiny source-bound caption contract; no game, GPU, package or full build."""
from __future__ import annotations
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile
import unittest
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import build_native_labels as labels
import instrument_texture_label_units as hook


def consumer(source, unit, ranges):
    chunks = []
    for begin, end in ranges:
        a, b = f'L_{begin:08X}:\n', f'L_{end:08X}:\n'
        chunks.append(source[source.index(a):source.index(b)] + '    throw std::runtime_error("excluded fallthrough");\n')
    body = ''.join(chunks)
    targets = set(re.findall(r'^L_([0-9A-F]{8}):', body, re.M))
    cases = [(n,t) for n,t in re.findall(r'case (\d+)u: goto L_([0-9A-F]{8});', source) if t in targets]
    table = re.search(r'const std::uint16_t entries_' + unit + r'\[4096\] = \{.*?\n\};', source, re.S).group()
    missing = set(re.findall(r'goto L_([0-9A-F]{8})', body)) - targets
    traps = ''.join(f'L_{pc}: throw std::runtime_error("excluded branch {pc}");\n' for pc in sorted(missing))
    return table + f'\nvoid unit_{unit}(Cpu &c, std::uint32_t entry, std::uint32_t depth) {{\n dispatch_entry:\n switch(entry) {{\n' + ''.join(f'case {n}u: goto L_{t};\n' for n,t in cases) + f'default: fixture_external(c,0x{unit}u,entry,depth); return;\n}}\n' + body + traps + '}\n'


def write_consumers(aot, out, elf, p, digest):
    sources = {u: (aot / f'unit_{u}.cpp').read_text() for u in ('0001','0005','0006')}
    helpers = (ROOT / 'upstream/runtime/runtime/include/ps2/generated.hpp').read_text()
    header = hook.prefix(elf.read_bytes(),p,digest)
    header += '\nnamespace ps2 {\n' + re.search(r'^inline void set32\([^\n]+\n', helpers, re.M).group() + '}\n'
    header += '\nnamespace gen { using namespace ps2;\nconstexpr unsigned kMaxDepth = 192;\nvoid fixture_external(Cpu &,unsigned,unsigned,unsigned);\nvoid dispatch(Cpu &,unsigned,unsigned);\n'
    for unit in ('0001','0005','0006','008B','008F'):
        header += f'void unit_{unit}(Cpu &,std::uint32_t,std::uint32_t);\n'
    for unit in ('008B','008F'):
        header += f'void unit_{unit}(Cpu &c,std::uint32_t e,std::uint32_t d) {{ fixture_external(c,0x{unit}u,e,d); }}\n'
    for unit,ranges in [('0001',[(0x10694c,0x106a0c)]),('0005',[(0x116588,0x1166d0),(0x114a28,0x114a90)]),('0006',[(0x118b58,0x118b98),(0x118fe4,0x119060)])]:
        header += consumer(sources[unit],unit,ranges)
    header += '}\n'
    (out / 'texture_label_consumers.hpp').write_text(header)


class NativeLabelTests(unittest.TestCase):
    def test_existing_identity_and_native_style_domains(self):
        p, _ = labels.profile()
        self.assertEqual(len(p['labels']), 11)
        source = next(s for s in p['labels'] if s['ja'] == 'ヘルプ')
        r = dict(ja=source['ja'], rect=source['rect'], ru='Справка', render='Справка',
                 fill_rgba=[228,234,248,128], outline_rgba=[42,51,83,128], align='center', padding=1, letter_spacing=0)
        text, values, fill, outline = labels.fields(r, source)
        self.assertEqual(text, 'Справка'); self.assertEqual(values[3], 1)
        self.assertEqual(fill >> 24, 128); self.assertEqual(outline & 255, 42)
        self.assertEqual(labels.fields(dict(r, stroke_width=0.5), source)[1][2], 1)
        for key, value in [('fill_rgba',[1,2,3,255]), ('stroke_width',0.3), ('align','justify'), ('ru','Справка\t')]:
            with self.subTest(key=key), self.assertRaises(ValueError):
                changed = dict(r); changed.pop('render', None); changed[key] = value
                labels.fields(changed, source)

    def test_real_producer_consumer_and_opt_in(self):
        generated = os.environ.get('AT1_LABEL_GENERATED')
        source_dir = os.environ.get('AT1_LABEL_SOURCE_DIR')
        recipes = os.environ.get('AT1_LABEL_RECIPES')
        rpk = os.environ.get('AT1_LABEL_RPK')
        elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
        if not all((generated,source_dir,recipes,rpk)) or not elf.is_file():
            self.skipTest('exact read-only ELF/AOT/RPK/existing recipes required')
        p, digest = labels.profile()
        folder = Path(generated)
        before = hook.snapshot(folder, elf)
        with tempfile.TemporaryDirectory() as directory:
            out = Path(directory)
            payload = out / 'labels.at1labels'
            report = labels.compile_labels(recipes, source_dir, elf, rpk, payload)
            self.assertEqual(report['count'], 11)
            styled_recipes = labels.load(recipes)
            for asset in styled_recipes['assets']:
                if asset['id'] == 'r2269-m8':
                    for region in asset['text_regions']:
                        if region['ja'] == 'ヘルプ':
                            region.update(font_size=16, minimum_font_size=16, stroke_width=0.5, fill_rgba=[228,234,248,128],
                                          outline_rgba=[42,51,83,128], align='center', padding=1, letter_spacing=1)
            styled_path = out / 'existing-recipes-edited.json'
            styled_path.write_text(json.dumps(styled_recipes, ensure_ascii=False))
            styled_payload = out / 'styled.at1labels'
            labels.compile_labels(styled_path, source_dir, elf, rpk, styled_payload)
            result = hook.instrument(folder, out / 'aot', elf, before)
            changed = {name for name,h in result['files'].items() if h != before['files'][name]}
            self.assertEqual(changed, {'unit_0005.cpp','unit_0006.cpp'})
            write_consumers(out / 'aot',out,elf,p,digest)
            for unit, insertion, marker in [('0005',hook.CENTER_INSERTION,'L_00116690:\n'),('0006',hook.INSERTION,hook.ENTRY)]:
                recovered = (out / 'aot' / f'unit_{unit}.cpp').read_text().removeprefix(hook.prefix(elf.read_bytes(),p,digest))
                self.assertEqual(recovered.replace(hook.PACKET_INSERTION, '').replace(marker + insertion, marker, 1), (folder / f'unit_{unit}.cpp').read_text())
            self.assertEqual(hook.inventory(folder), before['files'])
            binary = out / 'labels-test'
            cmd = [*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-Wno-unused-label','-Wno-attributes',
                   '-fsanitize=address,undefined','-fno-sanitize-recover=all','-fno-omit-frame-pointer','-no-pie',
                   '-I'+str(out),'-I'+str(ROOT / 'native'),'-I'+str(ROOT / 'upstream/runtime/runtime/include'),
                   str(ROOT / 'tests/native_texture_labels_test.cpp'),str(ROOT / 'native/at1_texture_labels.cpp'),'-o',str(binary)]
            build = subprocess.run(cmd,text=True,capture_output=True,timeout=90)
            self.assertEqual(build.returncode,0,build.stdout+build.stderr)
            cases = []
            bad = out / 'bad.at1labels'; bad.write_bytes(payload.read_bytes() + b'!')
            for mode,path in [('enabled',payload),('styled',styled_payload),('no-font',payload),('disabled',None),('disabled',bad)]:
                env = dict(os.environ); env.pop('PS2_AT1_NATIVE_LABELS',None)
                if path: env['PS2_AT1_NATIVE_LABELS'] = str(path)
                run = subprocess.run([str(binary),str(elf),mode],env=env,text=True,capture_output=True,timeout=15)
                self.assertEqual(run.returncode,0,run.stdout+run.stderr)
                cases.append(json.loads(run.stdout))
            if destination := os.environ.get('AGENT_OUT_DIR'):
                paths = ('native/at1_texture_labels.hpp','native/at1_texture_labels.cpp','tools/build_native_labels.py','tools/instrument_texture_label_units.py','config/game-bindings/slps-25604-texture-labels.json','tests/native_texture_labels_test.cpp','tests/test_native_texture_labels.py')
                receipt = {'status':'passed','cases':cases,'catalog':report,'changed_units':sorted(changed),'compile_command':cmd,
                    'sources':{s:hashlib.sha256((ROOT/s).read_bytes()).hexdigest() for s in paths},'game_launched':False,
                    'controlled_boundaries':['font glyphs','native submit','SDK submission','final original sprite raster']}
                Path(destination,'native-texture-label-checks.json').write_text(json.dumps(receipt,ensure_ascii=False,indent=2)+'\n')
            print(json.dumps(cases))
if __name__ == '__main__': unittest.main()
