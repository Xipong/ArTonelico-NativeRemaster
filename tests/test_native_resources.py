"""CPU-only resource migration acceptance. Must run via scripts/agent-storage.
No game/GPU/input, no shared runtime/build/INI edits. Optional WINDOWS_CXX uses
existing llvm-mingw and executes only this isolated console fixture.
"""
from __future__ import annotations
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import unittest
from retail_test_inputs import private_path

P=Path(__file__).resolve().parents[1]
G=private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_GENERATED')
R=P/'upstream/runtime/runtime'
ELF=private_path('retail-files/SLPS_256.04', 'AT1_ELF')
RPK=private_path('retail-files/RPK.BIN', 'AT1_RPK')
FONT_REFERENCES=private_path('localization/retail-fonts', 'AT1_FONT_REFERENCES')
sys.path.insert(0,str(P/'tools'))
import build_native_resources as producer
import instrument_resource_units as instrumenter


def run(args):
    command=[str(a) for a in args]
    if command[0].endswith('.exe'):
        # The existing Windows SDK is read-only 0644 on WSL. Invoke through
        # Windows, not chmod/copy/install. Translate path arguments explicitly.
        native=winpath(Path(command[0])) if command[0].startswith('/') else command[0]
        quote=lambda s: "'"+str(s).replace("'","''")+"'"
        temp=winpath(Path(os.environ['TMPDIR']))
        script=f"$env:TEMP={quote(temp)};$env:TMP=$env:TEMP;& "+' '.join(quote(s) for s in [native,*command[1:]])+';exit $LASTEXITCODE'
        command=['powershell.exe','-NoProfile','-NonInteractive','-Command',script]
    r=subprocess.run(command,capture_output=True,text=True,timeout=240)
    if r.returncode:
        raise AssertionError(f'exit={r.returncode}: {args}\n{r.stdout}\n{r.stderr}')
    return r.stdout.strip()


def sha(p): return hashlib.sha256(p.read_bytes()).hexdigest()
def winpath(p): return run(['wslpath','-w',Path(p).absolute()])


def slices(folder,out):
    # Original bodies, not a synthetic loader/allocator implementation. The
    # instrumented 102298/10243c producer is taken from ACTUAL apply() output.
    ranges={
        '0000':[(0x100388,0x100404),(0x102298,0x1024f0),(0x10257c,0x102598),
                (0x102610,0x102748),(0x102a1c,0x102ef8),(0x103774,0x103ac4)],
        '00B5':[(0x3d4ec8,0x3d50f8),(0x3d5350,0x3d5a38),(0x3d5c40,0x3d5cf0),
                (0x3d6b50,0x3d71a0),(0x3d7350,0x3d7508)],
        '00B6':[(0x3dbf38,None)],'00B7':[(0x3dc000,0x3dc218)],
        '0090':[(0x343bb0,0x343bc0)],'0093':[(0x34c108,0x34c170)],
    }
    parts=['#include "at1_room_objects_source.hpp"\n#include "at1_scene_lists.hpp"\n#include "at1_geometry.hpp"\n#include "at1_pack_members.hpp"\n#include "units.hpp"\nnamespace gen {\nusing namespace ps2;\n']
    refs=set();bindings={};bases={}
    for unit,spans in ranges.items():
        source=(folder/f'unit_{unit}.cpp').read_text();body=''
        for lo,hi in spans:
            start=source.index(f'L_{lo:08X}:')
            end=source.index(f'L_{hi:08X}:') if hi else source.index('\n}',start)
            raw=source[start:end]
            bindings[f'{unit}:{lo:08x}-{hi or 0:08x}']=hashlib.sha256(raw.encode()).hexdigest()
            body+=raw
            if hi is not None:
                body+=f'\nthrow std::runtime_error("unexecuted slice fallthrough {hi:08X}");\n'
        for pc in (0x100388,0x1003c0,0x103784):
            body=body.replace(f'L_{pc:08X}:\n',f'L_{pc:08X}:\n    witness(c,0x{pc:x});\n')
        labels=set(re.findall(r'^(L_[0-9A-F]+):',body,re.M))
        missing=set(re.findall(r'goto (L_[0-9A-F]+);',body))-labels
        body+=''.join(f'\n{label}: throw std::runtime_error("unexecuted slice edge {label}");\n' for label in sorted(missing))
        table=re.search(r'const std::uint16_t entries_'+unit+r'\[4096\] = \{.*?\n\};',source,re.S)[0]
        cases=[(i,l) for i,l in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);',source) if l in labels]
        switch=''.join(f'case {i}u: goto {l};\n' for i,l in cases)
        refs.update(re.findall(r'\bunit_([0-9A-F]{4})\(c,',body))
        parts +=[table,f'\nvoid unit_{unit}(Cpu &c,std::uint32_t entry,std::uint32_t depth){{\ndispatch_entry:\nswitch(entry){{\n',
                 switch,f'default:throw std::runtime_error("unexecuted unit_{unit} entry "+std::to_string(entry));\n}}\n',body,'}\n']
        bases[unit]=int(re.search(r'^L_([0-9A-F]+):',source,re.M)[1],16)&~0x3fff
    for unit in sorted(refs-ranges.keys()-{'0001'}):
        parts.append(f'void unit_{unit}(Cpu &,std::uint32_t entry,std::uint32_t){{throw std::runtime_error("unexecuted unit_{unit}:"+std::to_string(entry));}}\n')
    parts +=['}\nvoid sliced_dispatch(Cpu &c,unsigned depth){switch(c.pc&~0x3fffu){\n']
    for unit,base in bases.items():
        parts.append(f'case 0x{base:x}: gen::unit_{unit}(c,gen::entries_{unit}[(c.pc-0x{base:x})>>2],depth);return;\n')
    parts +=['default:throw std::runtime_error("unexecuted sliced PC "+std::to_string(c.pc));}}\n']
    out.write_text(''.join(parts))
    return bindings


def test_logical_resource_ownership_at_retail_entry(tmp_path):
    if not (ELF and ELF.is_file() and G and G.is_dir()):
        raise unittest.SkipTest('retail ELF and original generated units required')
    generated = tmp_path / 'resource'
    instrumenter.instrument(G, generated, ELF)
    slices(generated, tmp_path / 'native_resources_slices.hpp')
    binary = tmp_path / 'resources'
    sources = ['at1_native_resources.cpp', 'at1_resource_package.cpp', 'at1_resource_file.cpp',
               'at1_native_lzr.cpp', 'at1_native_strings.cpp', 'at1_archive_io.cpp']
    run([os.getenv('CXX', 'c++'), '-std=c++20', '-O1', '-Wno-attributes', '-mavx2',
         '-I'+str(P/'native'), '-I'+str(R/'include'), '-I'+str(R.parent/'engine/include'),
         '-I'+str(generated), '-I'+str(tmp_path), P/'tests/native_resources_fixture.cpp',
         *(P/'native'/name for name in sources), '-o', binary])
    placeholder = tmp_path / 'empty.fp'
    placeholder.write_bytes(bytes(producer.ROOT_SIZE))
    for mode in ('catalog', 'handled', 'guards', 'yield', 'fatal', 'state'):
        assert 'PASS' in run([binary, mode, ELF, P/'game-data/fonts.at1res', placeholder])


class NativeResourcesTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if (not all(path is not None and path.is_file() for path in (ELF, RPK))
                or not all(path is not None and path.is_dir() for path in (G, FONT_REFERENCES))):
            raise unittest.SkipTest('retail ELF/RPK, generated AOT and font reference inputs required')
        if not os.environ.get('AGENT_OBJ_DIR') or not os.environ.get('AGENT_OUT_DIR'):
            raise RuntimeError('use scripts/agent-storage run')
        cls.obj=Path(os.environ['AGENT_OBJ_DIR'])/'native-resources'
        cls.out=Path(os.environ['AGENT_OUT_DIR'])/'native-resources'
        cls.obj.mkdir();cls.out.mkdir()
        cls.blob=cls.out/'game-data/fonts.at1res'
        cls.asset_receipt=producer.produce(ELF,RPK,FONT_REFERENCES,cls.blob,cls.out/'assets.json')
        corrupt=bytearray(cls.blob.read_bytes());corrupt[-1]^=1
        cls.blob.with_name('fonts.at1res.corrupt').write_bytes(corrupt)
        # Only this known 43KiB extent is read. No Source() full-RPK hash.
        cls.fp=cls.obj/'font.fp'
        with RPK.open('rb') as f:
            f.seek(producer.ROOT_SECTOR*2048);cls.fp.write_bytes(f.read(producer.ROOT_SIZE))
        cls.generated=cls.obj/'generated'
        cls.snapshot=instrumenter.validate(instrumenter.read_inputs(G),ELF)
        cls.aot=instrumenter.instrument(G,cls.generated,ELF,cls.snapshot)
        shutil.copyfile(cls.generated/instrumenter.RECEIPT,cls.out/instrumenter.RECEIPT)
        # Compact exact modified producer retained; all other units temporary.
        shutil.copyfile(cls.generated/'unit_0000.cpp',cls.out/'unit_0000.resource.cpp')
        bindings=slices(cls.generated,cls.obj/'native_resources_slices.hpp')
        cls.receipt=dict(scope='actual instrumented AOT caller/loader/allocator/free; controlled interrupt/cache-IO boundaries; no game boot',
            elf_sha256=producer.ELF_SHA256,blob_sha256=sha(cls.blob),aot_input=cls.snapshot,
            sources={str(p.relative_to(P)):sha(p) for p in [P/'native/at1_native_resources.hpp',P/'native/at1_native_resources.cpp',P/'native/at1_resource_package.cpp',P/'native/at1_resource_file.cpp',P/'native/at1_resource_file.hpp',P/'native/at1_native_lzr.hpp',P/'native/at1_native_lzr.cpp',P/'tools/build_native_resources.py',P/'tools/instrument_resource_units.py',Path(__file__),P/'tests/native_resources_fixture.cpp']},
            original_aot_slices=bindings,
            runtime_headers={str(p.relative_to(R)):sha(p) for p in (R/'include/ps2').glob('*.hpp') if p.name in ('cpu.hpp','generated.hpp','memory.hpp','mmi.hpp','fpu.hpp','vu.hpp')},
            platforms={})
        shutil.copyfile(cls.obj/'native_resources_slices.hpp',cls.out/'native_resources_slices.hpp')
        cls.binaries=[]
        sources=[P/'tests/native_resources_fixture.cpp', *(P/'native'/name for name in (
            'at1_native_resources.cpp','at1_resource_package.cpp','at1_resource_file.cpp',
            'at1_native_lzr.cpp','at1_native_strings.cpp','at1_archive_io.cpp'))]
        compiler=os.environ.get('CXX') or shutil.which('clang++')
        if not compiler:
            raise RuntimeError('existing Clang C++20 compiler required')
        exe=cls.obj/'native-resources'
        args=[compiler,'-std=c++20','-O1','-g0','-Wno-unused-label','-Wno-unused-variable',
            '-I'+str(P/'native'),'-I'+str(R/'include'),'-I'+str(R.parent/'engine/include'),'-I'+str(cls.generated),'-I'+str(cls.obj),
            *sources,'-o',exe]
        run(args);cls.binaries.append(('linux',exe,False))
        cls.receipt['platforms']['linux']={'compiler':run([compiler,'--version']).splitlines()[0],'binary_sha256':sha(exe),'cases':{}}
        if os.environ.get('WINDOWS_CXX'):
            exe=cls.obj/'native-resources.exe';compiler=Path(os.environ['WINDOWS_CXX'])
            args=[compiler,'-std=c++20','-O1','-g0','-static','-Wno-unused-label','-Wno-unused-variable',
                '-I'+winpath(P/'native'),'-I'+winpath(R/'include'),'-I'+winpath(R.parent/'engine/include'),'-I'+winpath(cls.generated),'-I'+winpath(cls.obj),
                *map(winpath,sources),'-o',winpath(exe)]
            run(args);cls.binaries.append(('windows',exe,True))
            cls.receipt['platforms']['windows']={'compiler':run([compiler,'--version']).splitlines()[0],'binary_sha256':sha(exe),'cases':{}}
        for platform,binary,_ in cls.binaries:
            shutil.copyfile(binary,cls.out/('fixture-'+platform+('.exe' if platform=='windows' else '')))
        cls.save()

    @classmethod
    def save(cls): (cls.out/'acceptance.json').write_text(json.dumps(cls.receipt,indent=2)+'\n')

    def case(self,mode):
        for platform,exe,windows in self.binaries:
            paths=[ELF,self.blob,self.fp]
            result=run([exe,mode,*[winpath(p) if windows else p for p in paths]])
            self.assertIn('PASS',result)
            self.receipt['platforms'][platform]['cases'][mode]=result
            print(platform,mode,result,flush=True);self.save()

    def test_01_bounded_reader(self):self.case('reader')
    def test_02_handled_actual_aot(self):self.case('handled')
    def test_03_original_fallback(self):
        for mode in ('fallback','wrong-binding','missing','corrupt'):self.case(mode)
    def test_04_preflight_guards(self):self.case('guards')
    def test_05_depth_unwind(self):self.case('yield')
    def test_06_postallocation_fatal(self):self.case('fatal')
    def test_06b_pending_state_reset_lifecycle(self):self.case('state')
    def test_07_instrumentation_source_guards(self):
        files=instrumenter.read_inputs(G)
        bad=dict(files);bad['unit_0000.cpp']=bad['unit_0000.cpp'].replace(b'c.r[29].w[0] - 304u',b'c.r[29].w[0] - 320u',1)
        with self.assertRaisesRegex(ValueError,'body drift'):instrumenter.validate(bad,ELF)
        files2=instrumenter.read_inputs(self.generated)
        with self.assertRaisesRegex(ValueError,'already'):instrumenter.validate(files2,ELF)
        with self.assertRaisesRegex(ValueError,'fresh'):instrumenter.instrument(G,self.generated,ELF)
        wrong=dict(self.snapshot,elf_sha256='0'*64)
        with self.assertRaisesRegex(ValueError,'snapshot drift'):instrumenter.instrument(G,self.obj/'refused-binding',ELF,wrong)
        self.assertFalse((self.obj/'refused-binding').exists())
        self.receipt['instrumentation_guards']='loader drift/double hook/existing output/wrong snapshot PASS';self.save()

    def test_08_producer_reference_and_fresh_output(self):
        self.assertEqual(self.asset_receipt['rpk_bytes_read'],43008)
        self.assertEqual(len(self.asset_receipt['assets']),9)
        self.assertEqual(sha(self.blob),producer.BLOB_SHA256)
        with self.assertRaisesRegex(ValueError,'fresh'):
            producer.produce(ELF,RPK,FONT_REFERENCES,self.blob,self.out/'never.json')
        with self.assertRaises((ValueError,FileNotFoundError)):
            producer.build(ELF,RPK,self.obj/'missing-references')
        # No unnoticed shared source changes during acceptance.
        for relative,digest in self.receipt['sources'].items():self.assertEqual(sha(P/relative),digest,relative)
        self.receipt['producer_guards']='exact nine independent references/fresh output/missing reference PASS';self.save()


if __name__=='__main__':unittest.main(verbosity=2)
