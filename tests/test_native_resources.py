"""CPU-only resource migration acceptance. Must run via scripts/agent-storage.
No game/GPU/input, no shared runtime/build/INI edits. Optional WINDOWS_CXX uses
existing llvm-mingw and executes only this isolated console fixture.
"""
from __future__ import annotations
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import unittest
from native_fixture_build import runtime_core, core_includes
from retail_test_inputs import private_path
from aot_slices import dispatch_source, external_stubs, unit_source

P=Path(__file__).resolve().parents[1]
G=private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_GENERATED')
R=P/'upstream/runtime/runtime'
ELF=private_path('retail-files/SLPS_256.04', 'AT1_ELF')
RPK=private_path('retail-files/RPK.BIN', 'AT1_RPK')
FONT_REFERENCES=private_path('localization/retail-fonts', 'AT1_FONT_REFERENCES')
sys.path.insert(0,str(P/'tools'))
import build_native_resources as producer
from native_compilation_fixture import compilation, compile_until
from aot_stage import read_inputs, file_hashes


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
    # native 102298/10243c producer comes from the admitted compilation.
    ranges={
        '0000':[(0x100388,0x100404),(0x102298,0x1024f0),(0x10257c,0x102598),
                (0x102610,0x102748),(0x102a1c,0x102ef8),(0x103774,0x103ac4)],
        '00B5':[(0x3d4ec8,0x3d50f8),(0x3d5350,0x3d5a38),(0x3d5c40,0x3d5cf0),
                (0x3d6b50,0x3d71a0),(0x3d7350,0x3d7508)],
        '00B6':[(0x3dbf38,None)],'00B7':[(0x3dc000,0x3dc218)],
        '0090':[(0x343bb0,0x343bc0)],'0093':[(0x34c108,0x34c170)],
    }
    parts=['#include "at1_guest_source_ram.hpp"\n#include "at1_room_objects_source.hpp"\n#include "at1_scene_lists.hpp"\n#include "at1_geometry.hpp"\n#include "at1_pack_members.hpp"\n#include "units.hpp"\nnamespace gen {\nusing namespace ps2;\n']
    bindings={};units={}
    sources={unit:(folder/f'unit_{unit}.cpp').read_text() for unit in ranges}
    for unit,spans in ranges.items():
        source=sources[unit];body=''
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
        units[unit]=unit_source(source,unit,body)
    parts.extend(units.values())
    parts += [external_stubs(units,provided={'0001'}),'}\n',dispatch_source(sources)]
    out.write_text(''.join(parts))
    return bindings


def test_logical_resource_ownership_at_retail_entry(tmp_path):
    if not (ELF and ELF.is_file() and G and G.is_dir()):
        raise unittest.SkipTest('retail ELF and original generated units required')
    generated = tmp_path / 'resource'
    compile_until(generated, 'resource', raw=G, elf=ELF)
    slices(generated, tmp_path / 'native_resources_slices.hpp')
    binary = tmp_path / 'resources'
    sources = ['at1_native_resources.cpp', 'at1_resource_package.cpp', 'at1_resource_file.cpp',
               'at1_native_lzr.cpp', 'at1_native_strings.cpp', 'at1_archive_io.cpp']
    run([os.getenv('CXX', 'c++'), '-std=c++20', '-O1', '-Wno-attributes', '-mavx2',
         '-I'+str(P/'native'), '-I'+str(R/'include'), '-I'+str(R/'src'), '-I'+str(R.parent/'engine/include'),
         *('-I'+str(path) for path in core_includes()),'-I'+str(generated), '-I'+str(tmp_path), P/'tests/native_resources_fixture.cpp',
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
        cls.snapshot={'elf_sha256':sha(ELF),'files':file_hashes(read_inputs(G))}
        product=compilation('resource',raw=G,elf=ELF)
        product.write(cls.generated)
        cls.aot=product.stages['resource']
        (cls.out/'resource-transform.json').write_text(json.dumps(cls.aot,indent=2)+'\n')
        # Compact exact modified producer retained; all other units temporary.
        shutil.copyfile(cls.generated/'unit_0000.cpp',cls.out/'unit_0000.resource.cpp')
        bindings=slices(cls.generated,cls.obj/'native_resources_slices.hpp')
        cls.receipt=dict(scope='actual instrumented AOT caller/loader/allocator/free; controlled interrupt/cache-IO boundaries; no game boot',
            elf_sha256=producer.ELF_SHA256,blob_sha256=sha(cls.blob),aot_input=cls.snapshot,
            sources={**product.sources, **{str(p.relative_to(P)):sha(p) for p in
                (Path(__file__),P/'tests/native_resources_fixture.cpp')}},
            original_aot_slices=bindings,
            runtime_headers={'include/ps2/memory.hpp':sha(R/'include/ps2/memory.hpp'),
                             **{'core/runtime/include/ps2/'+name:sha(runtime_core()/'runtime/include/ps2'/name)
                                for name in ('cpu.hpp','generated.hpp','mmi.hpp','fpu.hpp','vu.hpp')}},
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
            '-I'+str(P/'native'),'-I'+str(R/'include'), '-I'+str(R/'src'),'-I'+str(R.parent/'engine/include'),*('-I'+str(path) for path in core_includes()),'-I'+str(cls.generated),'-I'+str(cls.obj),
            *sources,'-o',exe]
        run(args);cls.binaries.append(('linux',exe,False))
        cls.receipt['platforms']['linux']={'compiler':run([compiler,'--version']).splitlines()[0],'binary_sha256':sha(exe),'cases':{}}
        if os.environ.get('WINDOWS_CXX'):
            exe=cls.obj/'native-resources.exe';compiler=Path(os.environ['WINDOWS_CXX'])
            args=[compiler,'-std=c++20','-O1','-g0','-static','-Wno-unused-label','-Wno-unused-variable',
                '-I'+winpath(P/'native'),'-I'+winpath(R/'include'), '-I'+winpath(R/'src'),'-I'+winpath(R.parent/'engine/include'),*('-I'+winpath(path) for path in core_includes()),'-I'+winpath(cls.generated),'-I'+winpath(cls.obj),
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

    def test_02_handled_actual_aot(self):self.case('handled')
    def test_03_original_fallback(self):
        for mode in ('fallback','wrong-binding','missing','corrupt'):self.case(mode)
    def test_04_preflight_guards(self):self.case('guards')
    def test_05_depth_unwind(self):self.case('yield')
    def test_06_postallocation_fatal(self):self.case('fatal')
    def test_06b_pending_state_reset_lifecycle(self):self.case('state')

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
