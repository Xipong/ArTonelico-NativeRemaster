"""Execute real inventory/validator functions with synthetic source bindings."""
import ast
import copy
import hashlib
import io
import json
from pathlib import Path
import re
import tempfile
import types
import unittest
import zipfile
ROOT=Path(__file__).resolve().parents[1]
MARKER=b"Path(__file__).with_name('at1_lzr.py')\n"

def functions(file,names,scope):
    nodes=[n for n in ast.parse((ROOT/'tools'/file).read_text()).body if isinstance(n,ast.FunctionDef) and n.name in names]
    assert {n.name for n in nodes}==set(names)
    exec(compile(ast.Module(body=nodes,type_ignores=[]),file,'exec'),scope)
    return scope

def fail(message):raise ValueError(message)
def binding(data):return {'size':len(data),'sha256':hashlib.sha256(data).hexdigest()}

def builder():
    tree=ast.parse((ROOT/'tools/build_windows.py').read_text());scope={'Path':Path,'ast':ast,'json':json,'file_binding':lambda p:binding(p.read_bytes())}
    for n in tree.body:
        if isinstance(n,ast.Assign) and any(isinstance(t,ast.Name) and t.id in ('TEXTURE_LABEL_TOOLS','TEXTURE_LABEL_PROFILE','TEXTURE_LABEL_RECEIPT','COMPOSITION_IMPORTS','TEXTURE_LABEL_DEPENDENCIES') for t in n.targets):
            exec(compile(ast.Module(body=[n],type_ignores=[]),'constants','exec'),scope)
    functions('build_windows.py',('composition_source_tools','texture_label_tools','texture_label_source_files'),scope)
    scope['TEXTURE_LABEL_NATIVE_SOURCES']={}
    return types.SimpleNamespace(**scope)

class DeliveryTests(unittest.TestCase):
    def test_retained_opening_gate_source_receipt_includes_codec(self):
        tree=ast.parse((ROOT/'tests/test_native_opening_payload.py').read_text())
        values=[n.value for n in ast.walk(tree) if isinstance(n,ast.Constant) and isinstance(n.value,str)]
        self.assertIn('tools/artonelico_resources.py',values)
        self.assertIn('tools/at1_lzr.py',values)

    def test_actual_texture_producer_binds_sibling_and_rejects_missing(self):
        b=builder()
        with tempfile.TemporaryDirectory() as d:
            root=Path(d)
            for name in b.texture_label_tools():
                p=root/name;p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes(b'invented source')
            (root/b.TEXTURE_LABEL_PROFILE).write_text(json.dumps({'format':'at1-texture-label-binding-v1'}))
            self.assertEqual(set(b.texture_label_source_files(root)),set(b.texture_label_tools()))
            codec=root/'tools/at1_lzr.py';codec.unlink()
            with self.assertRaisesRegex(ValueError,'missing/symlink'):b.texture_label_source_files(root)
            codec.write_bytes(b'codec1')
            current=b.texture_label_source_files(root);self.assertEqual(current['tools/at1_lzr.py'],binding(b'codec1'))
            codec.write_bytes(b'codec2');self.assertNotEqual(b.texture_label_source_files(root),current)

    def test_actual_source_player_validator_requires_complete_dependencies(self):
        b=builder();sha='a'*64
        scope={'build_helper':lambda:b,'verified_source_files':lambda r:r,'TEXTURE_LABEL_NATIVE_FILES':(),
               'TEXTURE_LABEL_PACKAGE':'native-labels.bin','SHA':re.compile('[0-9a-f]{64}'),'fail':fail,'json':json}
        verify=functions('package_port.py',('verify_texture_labels',),scope)['verify_texture_labels']
        for kind in ('source','player'):
            for current in (False,True):
                payloads={n:b'invented source' for n in (b.texture_label_tools() if current else b.TEXTURE_LABEL_TOOLS)}
                sources={n:binding(v) for n,v in payloads.items()}
                manifest={'kind':kind,'files':copy.deepcopy(sources),'provenance':{'texture_label_source_files':sources,
                    'canonical_native_sources':{'native/at1_native_ui.hpp':sha},'runtime_source':{'runtime/include/at1_native_ui.hpp':sha}}}
                buf=io.BytesIO()
                with zipfile.ZipFile(buf,'w') as z:
                    for n,v in payloads.items():z.writestr(n,v)
                with zipfile.ZipFile(buf) as z:
                    names=set(payloads) if kind=='source' else set();required=set()
                    if not current:
                        with self.assertRaisesRegex(ValueError,'inventory missing'):verify(z,manifest,names,required)
                        continue
                    verify(z,manifest,names,required)
                    if kind=='source':
                        self.assertEqual('tools/at1_lzr.py' in required,current)
                        if current:
                            missing=copy.deepcopy(manifest);del missing['provenance']['texture_label_source_files']['tools/at1_lzr.py']
                            with self.assertRaisesRegex(ValueError,'inventory missing'):verify(z,missing,names,set())
                            drift=copy.deepcopy(manifest);drift['files']['tools/at1_lzr.py']['sha256']='b'*64
                            with self.assertRaisesRegex(ValueError,'binding mismatch'):verify(z,drift,names,set())
