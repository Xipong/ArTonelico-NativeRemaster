"""Private Windows Actions build bundle, not a PLAYER/release acceptance.

Fresh, SHA-bound build following docs/portable-package.md. Never packages the
ELF, generated game code, game assets, localization, or private font catalogs.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import urllib.request
import zipfile

DEPS = {
 'llvm': ('https://github.com/mstorsjo/llvm-mingw/releases/download/20260616/llvm-mingw-20260616-ucrt-x86_64.zip','b9b68a4d276e16fa25802aaba458e4638f64b3884c290aaccdc2d87083b6ca35'),
 'cmake': ('https://github.com/Kitware/CMake/releases/download/v3.31.8/cmake-3.31.8-windows-x86_64.zip','81aa9964dbabd71fe02e7ec50472fd3ad56138c49944515ece9001efbff8d719'),
 'ninja': ('https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip','07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65'),
 'sdl': ('https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-devel-2.32.10-mingw.zip','f15cff5fca62ec9381a016ef1d42a95c638cd72d2f226ba5781c76fe43dbd1ac'),
 'wgpu': ('https://github.com/gfx-rs/wgpu-native/releases/download/v29.0.1.1/wgpu-windows-x86_64-gnu-release.zip','d471e3614733c1d4ddd61bfd19868356477d0d37bf531bf8c6cb64a7f579bd2a'),
}
ELF_SHA='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
BINARIES={'ArTonelico.exe','SDL2.dll','libc++.dll','libunwind.dll','libwinpthread-1.dll'}
def digest(path): return hashlib.sha256(Path(path).read_bytes()).hexdigest()
def run(*args, **kwargs):
    print('+', ' '.join(map(str,args)),flush=True)
    return subprocess.run(list(map(str,args)),check=True,**kwargs)
def unpack(archive,destination):
    with zipfile.ZipFile(archive) as z:
        for i in z.infolist():
            name=i.filename.replace('\\','/')
            if name.startswith('/') or ':' in name or '..' in name.split('/') or (i.external_attr>>16)&0o170000==0o120000:
                raise ValueError('unsafe dependency archive member')
        z.extractall(destination)
def inventory(root):
    result={}
    for p in root.rglob('*'):
        if not p.is_file(): continue
        rel=p.relative_to(root).as_posix()
        if p.is_symlink() or not (rel in BINARIES or rel in {'BUILD-README.txt','build-receipt.json'} or (rel.startswith('notices/') and p.suffix.lower() in {'.txt','.md','.h'})):
            raise ValueError('unapproved artifact file: '+rel)
        result[rel]=digest(p)
    return result

def main():
    ap=argparse.ArgumentParser();ap.add_argument('--sha',required=True);ap.add_argument('--work',type=Path,required=True);ap.add_argument('--output',type=Path,required=True);a=ap.parse_args()
    if os.name!='nt': raise RuntimeError('Requires native Windows runner')
    if not re.fullmatch('[0-9a-f]{40}',a.sha): raise ValueError('immutable lowercase commit SHA required')
    src=Path(__file__).resolve().parents[1]
    head=subprocess.check_output(['git','rev-parse','HEAD'],cwd=src,text=True).strip()
    if head!=a.sha: raise ValueError('checkout SHA mismatch')
    if subprocess.check_output(['git','status','--porcelain'],cwd=src,text=True).strip(): raise ValueError('checkout must be clean')
    work=a.work.resolve();out=a.output.resolve()
    if work.exists() or out.exists() or src in work.parents or src in out.parents: raise ValueError('fresh work/output outside checkout required')
    work.mkdir(parents=True);out.mkdir(parents=True)
    elf=src/'game-data/boot.elf'
    if digest(elf)!=ELF_SHA: raise ValueError('retail ELF mismatch')
    sys.path.insert(0,str(src/'tools'))
    from ci_wgpu_notices import prepare as prepare_wgpu_notices
    notices=out/'notices';notices.mkdir()
    notice_packages=prepare_wgpu_notices(notices/'wgpu')
    for name,(url,sha) in DEPS.items():
        archive=work/(name+'.zip');urllib.request.urlretrieve(url,archive)
        if digest(archive)!=sha: raise ValueError('dependency hash mismatch: '+name)
        unpack(archive,work/name);archive.unlink()
    llvm=work/'llvm/llvm-mingw-20260616-ucrt-x86_64';cc=llvm/'bin/clang++.exe'
    cmake=work/'cmake/cmake-3.31.8-windows-x86_64/bin/cmake.exe';ninja=work/'ninja/ninja.exe'
    sdl=work/'sdl/SDL2-2.32.10/x86_64-w64-mingw32';wgpu=work/'wgpu'
    for required in [cc,cmake,ninja,sdl/'bin/SDL2.dll',sdl/'lib/cmake/SDL2/sdl2-config.cmake',wgpu/'lib/libwgpu_native.a']:
        if not required.is_file():raise ValueError('missing SDK input: '+str(required))
    os.environ['PATH']=str(cc.parent)+os.pathsep+os.environ['PATH']
    runtime=src/'upstream/runtime';build=work/'build'
    configure=[cmake,'-S',runtime,'-B',build,'-G','Ninja','-DCMAKE_BUILD_TYPE=Release','-DCMAKE_CXX_FLAGS=-ffp-contract=off','-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',f'-DCMAKE_CXX_COMPILER={cc}',f'-DCMAKE_MAKE_PROGRAM={ninja}',f'-DSDL2_DIR={sdl}/lib/cmake/SDL2',f'-DPS2_WGPU_DIR={wgpu}']
    run(*configure);run(cmake,'--build',build,'--target','eerecomp','--parallel','2')
    sys.path.insert(0,str(src/'tools'))
    from build_windows import bootstrap_entries,apply_api_transform,validate_native_sources,NATIVE_TRANSFORMS
    validate_native_sources(runtime,ui_text_hooks=True,name_text_hooks=True,battle_pointer_hooks=True,texture_label_hooks=True)
    entries=work/'entries.txt';entries.write_text(''.join(f'{v:x}\n' for v in bootstrap_entries(elf).values()))
    current=work/'raw';run(build/'eerecomp.exe',elf,'--entries',entries,'--out',current)
    def bound(stage):
        nonlocal current
        script=src/f'tools/instrument_{stage}_units.py';binding=work/f'{stage}.json';nxt=work/('generated-'+stage)
        run(sys.executable,script,'snapshot','--input',current,'--elf',elf,'--binding',binding)
        run(sys.executable,script,'apply','--input',current,'--elf',elf,'--binding',binding,'--output',nxt)
        current=nxt
    def api(stage,receipt_name,**options):
        nonlocal current
        nxt=work/('generated-'+stage)
        result=apply_api_transform(src/f'tools/instrument_{stage}_units.py',current,nxt,elf,**options)
        receipt=nxt/receipt_name
        if receipt.exists():
            if json.loads(receipt.read_text())!=result:
                raise ValueError(stage+' instrumenter receipt/return mismatch')
        else:
            with receipt.open('x',encoding='utf-8') as stream:
                json.dump(result,stream,indent=2);stream.write('\n')
        current=nxt
    for stage, receipt_name in NATIVE_TRANSFORMS:
        if stage in ('fastboot','dialogue_pointer','pointer','recipe_pointer','menu_keyboard','battle_pointer'):
            api(stage, receipt_name, **({'desktop_modal':True} if stage in ('pointer','recipe_pointer') else {}))
        else:
            bound(stage)
    instrumentation={stage:{'script_sha256':digest(src/f'tools/instrument_{stage}_units.py'),
                            'receipt_sha256':digest(current/receipt_name)}
                     for stage,receipt_name in NATIVE_TRANSFORMS}
    run(*configure,f'-DPS2_GENERATED={current}','-DPS2_GAME_LIB=','-DPS2_RUNTIME_LIB=')
    commands=json.loads((build/'compile_commands.json').read_text())
    main_commands=[c['command'] for c in commands if c['file'].replace('\\','/').endswith('/host/main.cpp')]
    if not main_commands or not all('PS2_GPU' in c and 'PS2_WINDOW' in c and 'AT1_EMBEDDED_PLAYER' in c for c in main_commands):
        raise ValueError('refusing runtime without native GPU/window/embedded entry definitions')
    run(cmake,'--build',build,'--target','ps2run','--parallel','2')
    shutil.copy2(build/'ps2run.exe',out/'ArTonelico.exe');shutil.copy2(sdl/'bin/SDL2.dll',out/'SDL2.dll')
    for name in ['libc++.dll','libunwind.dll','libwinpthread-1.dll']:
        if (cc.parent/name).is_file():shutil.copy2(cc.parent/name,out/name)
    from package_port import pe_imports,SYSTEM_DLLS
    pe_closure={}
    available={p.name.lower() for p in out.iterdir()}
    for binary in out.iterdir():
        if binary.suffix.lower() not in {'.exe','.dll'}:continue
        imports=pe_imports(binary);pe_closure[binary.name]=imports
        for deps in imports.values():
            for dep in deps:
                if dep.lower() not in available and dep.lower().removesuffix('.dll') not in SYSTEM_DLLS and not dep.lower().startswith(('api-ms-win-','ext-ms-win-')):
                    raise ValueError('unbundled PE dependency: '+binary.name+' -> '+dep)
    # Exercise the actual embedded player entrypoint without opening the game.
    help_result=run(out/'ArTonelico.exe','--help',capture_output=True,text=True)
    for flag in ['--game-data','--render-percent']:
        if flag not in help_result.stdout:raise ValueError('missing player option: '+flag)
    # Preparation/source-function fixtures, not a GPU/game acceptance claim.
    os.environ['CXX']='"'+str(cc)+'"'
    for test in ['test_ci_windows_runtime.py','test_ci_wgpu_notices.py','test_native_battle_captions.py']:
        run(sys.executable,'-m','unittest','discover','-s',src/'tests','-p',test,cwd=src)
    shutil.copy2(runtime/'LICENSE',notices/'runtime-LICENSE.txt')
    shutil.copy2(runtime/'runtime/src/ipu/NOTICE',notices/'ipu-NOTICE.txt')
    for base,label in [(src/'licenses','project'),(llvm,'llvm')]:
        for p in base.rglob('*'):
            if p.is_file() and any(t in p.name.lower() for t in ['license','notice','copying']) and p.suffix.lower() in {'','.txt','.md'}:
                target=notices/label/p.relative_to(base);target=target.with_name(target.name+'.txt') if not target.suffix else target
                target.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(p,target)
    shutil.copy2(sdl/'include/SDL2/SDL.h',notices/'SDL.h')
    (out/'BUILD-README.txt').write_text('Private CI runtime binary bundle, NOT a full PLAYER or validated release.\nAdd to a separate matching PLAYER copy, preserving its assets/config/localization. Supply your own game-data and optional exact caption catalog.\nStart ArTonelico.exe; all native producers are linked. Display options are in the in-game PC menu.\nNo game data, generated game sources, localization or private fonts/catalogs are included. No game/GPU/audio acceptance performed.\n',encoding='utf-8')
    receipt={'source_sha':head,'wgpu_notice_packages':notice_packages,'build_profile':'at1-native-pc-v1','native_instrumentation':instrumentation,'entrypoint':{'format':'at1-embedded-windows-v1','public':'ArTonelico.exe'},'pe_closure':pe_closure,'dependencies':DEPS,'elf_sha256':ELF_SHA,'files':inventory(out),'tests':'Windows --help and portable caption/source-function fixtures; retail consumer skipped without private catalog','game_gpu_tested':False,'release':False}
    (out/'build-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
    inventory(out)
if __name__=='__main__':main()
