"""Actual generic TIM2 wrapper/guest allocator/deferred packet CPU acceptance.
Private retail source is supplied externally; no scene or GPU execution claimed.
"""
import hashlib,json,os,shutil,subprocess,sys,re
from pathlib import Path
import pytest
from tim2_consumer_slices import slices
ROOT=Path(__file__).resolve().parents[1]

def test_actual_tim2_consumer(tmp_path):
    required=('AT1_ELF','AT1_NATIVE_DISC','AT1_NONFONT_REFERENCE_PROOF','AT1_RESOURCE_RAW_AOT')
    if not all(os.environ.get(x) for x in required):pytest.skip('private qualified inputs absent')
    elf,disc,proof_path,raw=[Path(os.environ[x]) for x in required]
    proof=json.loads(proof_path.read_text());reference=Path(proof['decoded_path'])
    digest=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
    assert proof['original_only'] is True and digest(reference)==proof['decoded_sha256']
    assert digest(elf)==proof['elf_sha256']=='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
    for name,expected in proof['resource_validation']['files'].items():
        assert digest(raw/name)==expected,name
    project=tmp_path/'project'
    for name in ('tools','native','config'):shutil.copytree(ROOT/name,project/name,ignore=shutil.ignore_patterns('__pycache__'))
    script=tmp_path/'prepare.py'
    script.write_text('''import sys,json,struct,hashlib
from pathlib import Path
sys.path.insert(0,sys.argv[1]+'/tools')
import build_native_resources as p, edit_native_resources as edit, instrument_resource_units as hooks
root,elf,disc,reference,raw=map(Path,sys.argv[1:])
refs=root/'refs';name='res/TIM/battle/AT_BATTLE.tm2';dest=refs/name;dest.parent.mkdir(parents=True);dest.write_bytes(reference.read_bytes())
r=p.produce(elf,None,refs,root/'original.at1res',root/'original.json',root_name='fpack/battle.fp',includes=[name+'.lzr'],manifest_header=root/'original.hpp',native_disc=disc)
reader=p._pak.PakReader(disc)
try:
 start,length,directory=p._iso.root_files(reader)['RPK.BIN'];fp=reader.read(start+r['root_sector']*2048,r['root_size'])
 (root/'original.fp').write_bytes(fp)
finally:reader.close()
b=bytearray(reference.read_bytes());picture=edit.inspect_tim2(b)['pictures'][0];at=picture['offset']+struct.unpack_from('<H',b,picture['offset']+12)[0];b[at]^=1
(root/'edited.tm2').write_bytes(b)
e=edit.produce(root/'original.at1res',root/'original.json',root/'config/native-resource-profile.json',[(0,root/'edited.tm2')],root/'edited')
(root/'config/native-resource-package.json').write_bytes((root/'edited/native-resource-package.json').read_bytes())
(root/'native/at1_resource_manifest.hpp').write_bytes((root/'edited/at1_resource_manifest.hpp').read_bytes())
# Actual current apply reloads the selected manifest from this owned project.
binding=hooks.validate(hooks.read_inputs(raw),elf)
hooks.instrument(raw,root/'generated',elf,binding)
(root/'source-binding.json').write_text(json.dumps(binding,indent=2))
''')
    subprocess.run([sys.executable,str(script),str(project),str(elf),str(disc),str(reference),str(raw)],check=True,capture_output=True,text=True,timeout=120)
    exe=compile_consumer(tmp_path,project/'native',project/'generated')
    damaged=bytearray((project/'edited/fonts.at1res').read_bytes());damaged[-1]^=1
    (project/'corrupt.at1res').write_bytes(damaged)
    for mode,expected in (('handled',project/'edited.tm2'),('unwind',project/'edited.tm2'),('fallback',reference),('old-binding',reference),('corrupt',reference)):
        source=project/('original.at1res' if mode=='old-binding' else 'corrupt.at1res' if mode=='corrupt' else 'edited/fonts.at1res')
        run_consumer(exe,mode,elf,source,project/'original.fp',expected)

def compile_consumer(tmp_path,native,generated):
    bindings=slices(generated,tmp_path/'tim2_consumer_slices.hpp')
    (tmp_path/'source-slices.json').write_text(json.dumps(bindings,indent=2))
    runtime_header=(ROOT/'upstream/runtime/runtime/include/ps2/generated.hpp').read_text()
    helpers=re.search(r'^inline void set32\([^\n]+\n',runtime_header,re.M)[0]
    helpers+=re.search(r'^inline constexpr std::uint32_t kMaxDepth = [^\n]+\n',runtime_header,re.M)[0]
    (tmp_path/'tim2_generated_boundary.hpp').write_text('#pragma once\n#include "ps2/cpu.hpp"\n#include "ps2/memory.hpp"\n#include "ps2/mmi.hpp"\nnamespace ps2 {\n'+helpers+
        'void call(Cpu&,std::uint32_t,std::uint32_t);void dispatch(Cpu&,std::uint32_t,std::uint32_t); bool preempt(Cpu&); void breakpoint(Cpu&,std::uint32_t); std::uint32_t mfc0(Cpu&,std::uint32_t,std::uint32_t); void set_interrupts(Cpu&,bool); }\n')
    (tmp_path/'units.hpp').write_text((generated/'units.hpp').read_text().replace('"ps2/generated.hpp"','"tim2_generated_boundary.hpp"'))
    exe=tmp_path/'consumer' 
    command=['g++','-std=c++20','-O1','-g','-Wno-unused-label','-Wno-unused-variable','-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie',
       '-I'+str(tmp_path),'-I'+str(native),'-I'+str(ROOT/'upstream/runtime/runtime/include'),'-I'+str(generated),
       str(ROOT/'tests/native_tim2_consumer_fixture.cpp'),str(native/'at1_native_resources.cpp'),str(native/'at1_resource_package.cpp'),str(native/'at1_resource_file.cpp'),
       str(native/'at1_native_lzr.cpp'),str(native/'at1_native_strings.cpp'),str(native/'at1_native_memory.cpp'),
       str(native/'at1_archive_io.cpp'),'-o',str(exe)]
    compiled=subprocess.run(command,capture_output=True,text=True,timeout=180)
    (tmp_path/'compile.log').write_text(compiled.stdout+compiled.stderr)
    assert compiled.returncode==0,compiled.stderr
    return exe

def run_consumer(exe,*args):
    result=subprocess.run([str(exe),*map(str,args)],capture_output=True,text=True,timeout=60)
    assert result.returncode==0,result.stdout+result.stderr
    assert 'ACTUAL_TIM2_CONSUMER PASS' in result.stdout
    return result.stdout


def test_source_index_keeps_exact_content_and_latched_palette(tmp_path):
    import shlex
    runtime = ROOT / 'upstream/runtime/runtime'
    gpu = runtime / 'src/render/gpu'
    exe = tmp_path / 'native-tim2-source-index'
    compiler = shlex.split(os.environ.get('CXX') or shutil.which('c++') or 'c++')
    subprocess.run([*compiler, '-std=c++20', '-O1', '-I'+str(gpu),
                    '-I'+str(runtime/'include'), '-I'+str(ROOT/'native'),
                    str(ROOT/'tests/native_tim2_source_index_cpu.cpp'),
                    str(gpu/'at1_hd_textures.cpp'), '-o', str(exe)],
                   check=True, timeout=120)
    subprocess.run([exe], check=True, timeout=20)
