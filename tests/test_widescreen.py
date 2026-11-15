"""Private source-bound, no-window tests. Run under agent-storage; no full game launch.
No generated game code is saved in the project; derived slices live only in AGENT_OUT_DIR.
"""
from __future__ import annotations
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import unittest

PROJECT = Path(__file__).resolve().parents[1]
PRIVATE = Path(os.environ.get('AT1_PRIVATE_ROOT', '/home/xipong/agent-work-main/builds/ArTonelicoNative/private'))
ELF = PRIVATE / 'retail-files/SLPS_256.04'
GENERATED = PRIVATE / 'generated/retail-2f0a3fe2-text-ascii'
RUNTIME = PRIVATE / 'runtime-desktop-v2/runtime/include'
SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'


def checked(args):
    result = subprocess.run(list(map(str,args)),capture_output=True,text=True,timeout=120)
    if result.returncode:
        raise AssertionError(f'{args}: exit={result.returncode}\n{result.stdout}\n{result.stderr}')
    return result.stdout


def slices(output):
    """Keep actual AOT consumers, trap every unselected edge. No invented camera math."""
    receipt = {}
    sources = {u:(GENERATED/f'unit_{u}.cpp').read_text() for u in ('0090','0028','0015')}
    def part(unit,lo,hi):
        text=sources[unit]
        body=text[text.index(f'L_{lo:08X}:'):text.index(f'L_{hi:08X}:')]
        receipt[f'{unit}:{lo:08x}-{hi:08x}']=hashlib.sha256(body.encode()).hexdigest()
        return body
    body=''.join(part('0090',lo,hi) for lo,hi in ((0x341c70,0x341cb8),(0x341f68,0x341f90),(0x342450,0x342788)))
    anchor='    c.f[21] = fp::ee::div(c.fcr31, c.f[21], c.f[19]);\n'
    if body.count(anchor)!=1: raise ValueError('3D consumer anchor drift')
    body=body.replace(anchor,anchor+'    selected_patch->projection_3d(c);\n')
    body=body.replace('unit_0090(', 'native_unit(')
    labels=set(re.findall(r'^(L_[0-9A-F]+):',body,re.M))
    cases=[(i,label) for i,label in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);',sources['0090']) if label in labels]
    switch=''.join(f'case {i}u:goto {label};\n' for i,label in cases)
    entry=dict((l,i) for i,l in cases)['L_00342450']
    projection=part('0028',0x1a24e0,0x1a2558).split('    set32(c.r[20], c.r[20].w[0] + 80u);')[0]
    projection=projection.split(':\n',1)[1]
    begin=projection.index('    c.r[14].sd[0] = ')
    end=projection.index('    c.f[0] = ld32((c.r[17].w[0] + 232u));',begin)+len('    c.f[0] = ld32((c.r[17].w[0] + 232u));\n')
    original=projection[begin:end]
    if len(original.splitlines())!=6: raise ValueError('2D six-word consumer drift')
    projection=projection[:begin]+'    if(!selected_patch->replace_2d_six_words(c)){\n'+original+'    }\n'+projection[end:]
    battle=sources['0015']
    battle_body=''
    for offset,field in ((31604,1088),(31612,1104)):
        pattern=r'    c.r\[15\].sd\[0\] = static_cast<std::int32_t>\(0x00A70000u\);\n    set32\(c.r\[15\], c.r\[15\].w\[0\] \+ '+str(offset)+r'u\);\n    c.f\[0\] = ld32\(\(c.r\[15\].w\[0\]\)\);\n    st32\(\(c.r\[4\].w\[0\] \+ '+str(field)+r'u\), c.f\[0\]\);\n'
        match=re.search(pattern,battle)
        if not match: raise ValueError('battle data consumer drift')
        battle_body+=match[0]
        receipt[f'0015:side-plane-{field}']=hashlib.sha256(match[0].encode()).hexdigest()
    code='#include "at1_widescreen.hpp"\n#include "ps2/generated.hpp"\n#include <stdexcept>\nusing namespace ps2;\nextern at1_widescreen::Patch *selected_patch;\n'
    code+='void native_unit(Cpu &c,std::uint32_t entry,std::uint32_t depth){switch(entry){'+switch+'default:throw std::runtime_error("unexecuted native slice edge");}\n'+body+'}\n'
    code+=f'void native_projection_3d(Cpu &c){{native_unit(c,{entry},0);}}\n'
    code+='void native_projection_2d(Cpu &c){\n'+projection+'}\n'
    code+='void native_battle_side_planes(Cpu &c){\n'+battle_body+'}\n'
    output.write_text(code)
    return receipt


class WidescreenTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not ELF.exists() or not GENERATED.exists():
            raise unittest.SkipTest('private exact-retail ELF/AOT not available')
        if not os.environ.get('AGENT_OUT_DIR'):
            raise RuntimeError('run through agent-storage, output ownership required')
        cls.out=Path(os.environ['AGENT_OUT_DIR'])

    def test_source_binding_and_words(self):
        data=ELF.read_bytes()
        self.assertEqual(hashlib.sha256(data).hexdigest(),SHA)
        phoff=struct.unpack_from('<I',data,28)[0]
        self.assertEqual(struct.unpack_from('<6I',data,phoff),(1,0x1000,0x100000,0x100000,9938616,12745834))
        words={0x3424b4:0,0x3424b8:0,0x3424bc:0x4613ad43,0x3424c0:0,
               0x1a24e8:0x3c0e00a8,0x1a24ec:0x25ce8814,0x1a24f0:0xc5c10000,
               0x1a24f4:0x46010002,0x1a24f8:0xe6800090,0x1a24fc:0xc62000e8,
               0xa77b74:0x44800000,0xa77b7c:0xc4800000,
               0x154f50:0x3c0f00a7,0x154f54:0x25ef7b74,
               0x154fd4:0x3c0f00a7,0x154fd8:0x25ef7b7c}
        for pc,word in words.items():self.assertEqual(struct.unpack_from('<I',data,pc-0xff000)[0],word,hex(pc))

    def test_native_consumers(self):
        source=self.out/'widescreen-private-slices.cpp'
        receipts=slices(source)
        binary=self.out/'widescreen-contract'
        cxx=os.environ.get('CXX') or shutil.which('clang++') or shutil.which('g++')
        self.assertTrue(cxx,'existing C++20 compiler required')
        checked([cxx,'-std=c++20','-O1','-Wall','-Wextra','-Werror',
                 '-Wno-unused-label','-Wno-unused-parameter',
                 '-I'+str(PROJECT/'native'),'-I'+str(RUNTIME),
                 PROJECT/'native/at1_widescreen.cpp',PROJECT/'tests/native_widescreen_test.cpp',source,'-o',binary])
        result=checked([binary,ELF])
        print(result,end='')
        receipt={'elf_sha256':SHA,'sources':{},'private_slice_sha256':receipts,'result':result,
                 'game_launched':False,'gs_checked':False,'hud_fmv_checked':False}
        for u in ('0090','0028','0015'):
            receipt['sources'][u]=hashlib.sha256((GENERATED/f'unit_{u}.cpp').read_bytes()).hexdigest()
        for path in ('native/at1_widescreen.hpp','native/at1_widescreen.cpp','tests/native_widescreen_test.cpp','tests/test_widescreen.py'):
            receipt['sources'][path]=hashlib.sha256((PROJECT/path).read_bytes()).hexdigest()
        (self.out/'widescreen-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')


if __name__=='__main__':unittest.main(verbosity=2)
