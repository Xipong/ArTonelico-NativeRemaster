"""Exact published decoder body and public wrapper semantics, using synthetic bytes."""
import ast
import copy
import hashlib
import importlib
from pathlib import Path
import random
import struct
import sys
import subprocess
import unittest
sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'tools'))
import at1_lzr as codec
import artonelico_resources as resource

PIN='062bff58767ecfce50661a7c46b43cd35ac37a69781cf6079eb5d51e1c24ae37'

def original_node():
    node=next(n for n in ast.parse(Path(codec.__file__).read_text()).body if isinstance(n,ast.FunctionDef))
    node=copy.deepcopy(node);node.args.kwonlyargs=[];node.args.kw_defaults=[]
    for child in ast.walk(node):
        if isinstance(child,ast.Name) and child.id=='error_type':child.id='FormatError'
    return node

def baseline():
    node=original_node();scope={'struct':struct,'FormatError':resource.FormatError}
    exec(compile(ast.fix_missing_locations(ast.Module(body=[node],type_ignores=[])),'published-lzr','exec'),scope)
    return scope['decompress_lzr']

def encoded(modes,payload,size):
    flags=bytearray((len(modes)+3)//4)
    for i,mode in enumerate(modes):flags[i//4]|=mode<<(6-(i%4)*2)
    return b'LZR\0'+struct.pack('<III',len(modes)*2,len(payload),size)+flags+payload

def outcome(call,data,limit):
    try:return ('ok',call(data,limit))
    except Exception as error:return(type(error),str(error))

class CodecTests(unittest.TestCase):
    def test_isolated_explicit_spec_import_ignores_path_shadowing(self):
        script = r"""
import importlib.util, pathlib, sys, types
path=pathlib.Path(sys.argv[1]);before=list(sys.path)
poison=types.ModuleType('at1_lzr')
def refuse(*args,**kwargs):raise AssertionError('wrong module')
poison.decompress_lzr=refuse;sys.modules['at1_lzr']=poison
spec=importlib.util.spec_from_file_location('original_resource_import',path)
module=importlib.util.module_from_spec(spec)
sys.modules[spec.name]=module
prior=set(sys.modules)
spec.loader.exec_module(module)
assert sys.path==before
assert sys.modules['at1_lzr'] is poison
assert not any(n.startswith('at1_lzr') for n in set(sys.modules)-prior)
assert module.decompress_lzr(b'LZR\0'+bytes(12))==b''
assert module.TextRecord.__module__=='original_resource_import'
"""
        result=subprocess.run([sys.executable,'-I','-c',script,str(Path(resource.__file__).resolve())],capture_output=True,text=True)
        self.assertEqual(result.returncode,0,result.stderr)

    def test_exact_original_body_ast(self):
        self.assertEqual(hashlib.sha256(ast.dump(original_node(),include_attributes=False).encode()).hexdigest(),PIN)

    def test_literal_runs_repeat_and_overlapping_reference(self):
        cases=[(encoded([0],b'A',1),b'A'),(encoded([1],b'\x03abc',3),b'abc'),
               (encoded([2],b'\x04Z',4),b'ZZZZ'),(encoded([0,3],b'A\x00\x15',6),b'AAAAAA'),
               (encoded([],b'',0),b''),(encoded([1],b'\x00',0),b'')]
        for data,expected in cases:
            with self.subTest(data=data):
                self.assertEqual(codec.decompress_lzr(data),expected)
                self.assertEqual(resource.decompress_lzr(data),expected)

    def test_order_errors_bounds_and_random_tokens_match_original(self):
        original=baseline();rng=random.Random(20261117)
        corpus=[b'',b'LZR\0',encoded([3],b'\0\x11',1),encoded([0],b'',1),encoded([2],b'\x04Z',3),encoded([0],b'A',2)]
        for _ in range(2000):
            modes=[rng.randrange(4) for _ in range(rng.randrange(12))]
            payload=rng.randbytes(rng.randrange(24));corpus.append(encoded(modes,payload,rng.randrange(64)))
        for i,data in enumerate(corpus):
            limit=(0,16,64)[i%3]
            self.assertEqual(outcome(resource.decompress_lzr,data,limit),outcome(original,data,limit))
        for data in corpus[:6]:
            for limit in (-1,None,True):
                self.assertEqual(outcome(resource.decompress_lzr,data,limit),outcome(original,data,limit))

    def test_injected_exception_and_default_value_error(self):
        class Custom(Exception):pass
        with self.assertRaisesRegex(Custom,'^Expected LZR NUL header$'):codec.decompress_lzr(b'',error_type=Custom)
        with self.assertRaisesRegex(ValueError,'^Expected LZR NUL header$'):codec.decompress_lzr(b'')
        self.assertIs(resource.TextRecord.__module__,resource.__name__)
