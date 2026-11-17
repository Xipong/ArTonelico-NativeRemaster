"""Byte-only metadata contract, no game assets or IO provider."""
import ast
from pathlib import Path
import struct
import sys
import unittest

TOOLS = Path(__file__).resolve().parents[1] / 'tools'
sys.path.insert(0, str(TOOLS))
from at1_tim2 import inspect_tim2

class LegacyError(ValueError):
    pass


def picture(alignment=0, count=1):
    stride = 16 if alignment == 0 else 128
    out = bytearray(b'TIM2' + bytes([4, alignment]) + struct.pack('<H', count) + bytes(8))
    for i in range(count):
        out.extend(bytes((-len(out)) % stride))
        p = bytearray(48)
        struct.pack_into('<IIIHH4BHHQQ', p, 0, 52, 0, 4, 48, 0, 0, 1, 0, 3, 1, 1, 123, 456)
        out.extend(p + b'RGBA')
    return bytes(out)


class Inspection(unittest.TestCase):
    def test_exact_metadata(self):
        for alignment in (0, 1):
            for count in (1, 2, 3):
                data = picture(alignment, count)
                result = inspect_tim2(data)
                self.assertEqual(result['pixel_decode'], 'not_requested')
                self.assertEqual(len(result['pictures']), count)
                for i, row in enumerate(result['pictures']):
                    self.assertEqual(row, dict(ordinal=i, offset=(16+64*i if alignment==0 else 128*(i+1)), size=52,
                        width=1, height=1, mipmaps=1, image_type=3, clut_type=0, clut_colors=0,
                        picture_format=0, image_bytes=4, clut_bytes=0, tex0='000000000000007b', tex1='00000000000001c8'))

    def test_errors_and_custom_type(self):
        cases = [(b'', 'invalid TIM2 header'), (b'NOPE'+bytes(12), 'invalid TIM2 header'),
                 (b'TIM2'+bytes([4,0])+bytes(10), 'invalid TIM2 picture count')]
        data = bytearray(picture())
        struct.pack_into('<I', data, 16, 53)
        cases.append((bytes(data), 'invalid TIM2 picture bounds'))
        data = bytearray(picture(1)); data[6:8] = b'\x02\0'
        cases.append((bytes(data), 'truncated TIM2 picture header'))
        for data, expected in cases:
            with self.subTest(expected=expected):
                with self.assertRaisesRegex(LegacyError, '^'+expected+'$'):
                    inspect_tim2(data, error_type=LegacyError)

    def test_unsupported_and_opaque(self):
        for v,a in ((2,0),(4,2)):
            data = b'TIM2'+bytes([v,a])+bytes(10)
            self.assertEqual(inspect_tim2(data), {'format':'TIM2','pixel_decode':'unsupported','reason':'version/alignment'})
        data = bytearray(picture()); data[35] = 255
        self.assertEqual(inspect_tim2(bytes(data))['pictures'][0]['image_type'],255)

    def test_no_io_dependencies_and_wrapper(self):
        tree = ast.parse((TOOLS/'at1_tim2.py').read_text())
        imports = [n.names[0].name for n in ast.walk(tree) if isinstance(n,ast.Import)]
        self.assertEqual(imports, ['struct'])
        tree = ast.parse((TOOLS/'asset_registry.py').read_text())
        fn = next(n for n in tree.body if isinstance(n,ast.FunctionDef) and n.name=='tim2_metadata')
        import types
        ns = {'inspect_tim2': inspect_tim2, 'ar': types.SimpleNamespace(FormatError=LegacyError)}
        exec(compile(ast.Module(body=[fn],type_ignores=[]),'<actual wrapper>','exec'),ns)
        self.assertEqual(ns['tim2_metadata'](picture()), inspect_tim2(picture()))
        with self.assertRaises(LegacyError): ns['tim2_metadata'](b'')

    def test_original_body_ast_parity(self):
        import hashlib
        tree=ast.parse((TOOLS/'at1_tim2.py').read_text())
        fn=next(n for n in tree.body if isinstance(n,ast.FunctionDef) and n.name=='inspect_tim2')
        # Original published body, with only ar.FormatError renamed to injected
        # error_type; even unsupported-layout and trailing-data behavior remains.
        body=ast.Module(body=fn.body,type_ignores=[])
        self.assertEqual(hashlib.sha256(ast.dump(body,include_attributes=False).encode()).hexdigest(),
                         '5792fab76f3c878059c279a17d3bedeb3887d7d3c3ef8a4c17c2023fc61bb50a')

    def test_actual_package_dependency_branch(self):
        import zipfile
        import io
        tree=ast.parse((TOOLS/'package_port.py').read_text())
        const=next(n for n in tree.body if isinstance(n,ast.Assign) and any(isinstance(t,ast.Name) and t.id=='SLICE_TOOLS' for t in n.targets))
        helper=next(n for n in tree.body if isinstance(n,ast.FunctionDef) and n.name=='slice_source_tools')
        ns={};exec(compile(ast.Module(body=[const,helper],type_ignores=[]),'<actual dependency closure>','exec'),ns)
        verify=next(n for n in tree.body if isinstance(n,ast.FunctionDef) and n.name=='verify_archive')
        branch=next(n for n in ast.walk(verify) if isinstance(n,ast.If) and any(isinstance(x,ast.Assign) and any(isinstance(t,ast.Name) and t.id=='tool_inventory' for t in x.targets) for x in n.body))
        start=next(i for i,n in enumerate(branch.body) if isinstance(n,ast.Assign) and any(isinstance(t,ast.Name) and t.id=='tool_inventory' for t in n.targets))
        end=next(i for i,n in enumerate(branch.body[start:],start) if isinstance(n,ast.If) and 'native slice tool inventory missing' in ast.unparse(n))
        gate=compile(ast.Module(body=branch.body[start:end+1],type_ignores=[]),'<actual ZIP inventory gate>','exec')
        def fail(msg): raise ValueError(msg)
        current=(TOOLS/'asset_registry.py').read_bytes()
        for source in (b'def tim2_metadata(data): pass\n',current):
            expected=ns['slice_source_tools'](source)
            buf=io.BytesIO()
            with zipfile.ZipFile(buf,'w') as z: z.writestr('tools/asset_registry.py',source)
            with zipfile.ZipFile(buf) as archive:
                env={**ns,'manifest':{'kind':'source'},'names':set(archive.namelist()),'archive':archive,
                     'tools':dict.fromkeys(expected,{}),'selected':(),'fail':fail}
                exec(gate,env)
                self.assertEqual(set(env['tool_inventory']),set(expected))
                wrong=dict(env['tools'])
                if source==current: wrong.pop('tools/at1_tim2.py')
                else: wrong['tools/at1_tim2.py']={}
                env['tools']=wrong
                with self.assertRaisesRegex(ValueError,'tool inventory'): exec(gate,env)
        self.assertIn('tools/at1_tim2.py',ns['slice_source_tools'](current))
        profile=ast.parse((TOOLS/'resource_profile.py').read_text())
        declaration=next(n for n in profile.body if isinstance(n,ast.Assign) and any(isinstance(t,ast.Name) and t.id=='BUILD_INPUTS' for t in n.targets))
        self.assertIn('tools/at1_tim2.py',ast.literal_eval(declaration.value))
