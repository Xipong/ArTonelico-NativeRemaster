"""Private Windows Actions build bundle, not a PLAYER/release acceptance.

SHA-bound build with a persistent compiler workspace. Never packages the
ELF, generated game code, game assets, localization, or private font catalogs.
"""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time
import urllib.request
import zipfile

DEPS = {
 'llvm': ('https://github.com/mstorsjo/llvm-mingw/releases/download/20260616/llvm-mingw-20260616-ucrt-x86_64.zip','b9b68a4d276e16fa25802aaba458e4638f64b3884c290aaccdc2d87083b6ca35'),
 'cmake': ('https://github.com/Kitware/CMake/releases/download/v3.31.8/cmake-3.31.8-windows-x86_64.zip','81aa9964dbabd71fe02e7ec50472fd3ad56138c49944515ece9001efbff8d719'),
 'ninja': ('https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-win.zip','07fc8261b42b20e71d1720b39068c2e14ffcee6396b76fb7a795fb460b78dc65'),
 'sdl': ('https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-devel-2.32.10-mingw.zip','f15cff5fca62ec9381a016ef1d42a95c638cd72d2f226ba5781c76fe43dbd1ac'),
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


def build_helpers():
    """Also support the absolute-path imports used by offline build fixtures."""
    path = Path(__file__).with_name('build_workspace.py')
    spec = importlib.util.spec_from_file_location('_at1_ci_build_workspace', path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def dependency_key():
    return hashlib.sha256(json.dumps(DEPS, sort_keys=True).encode()).hexdigest()[:20]


def notice_key():
    names = ('ci_wgpu_notices.py', 'ci_wgpu_legal_pins.json')
    files={name:digest(Path(__file__).with_name(name)) for name in names}
    files['Cargo.lock']=digest(Path(__file__).resolve().parents[1]/'native/hal/Cargo.lock')
    return hashlib.sha256(json.dumps(files,sort_keys=True).encode()).hexdigest()[:20]


def sdk_paths(root):
    llvm=root/'llvm/llvm-mingw-20260616-ucrt-x86_64'
    sdl=root/'sdl/SDL2-2.32.10/x86_64-w64-mingw32'
    return {'llvm':llvm, 'cc':llvm/'bin/clang++.exe',
            'cmake':root/'cmake/cmake-3.31.8-windows-x86_64/bin/cmake.exe',
            'ninja':root/'ninja/ninja.exe', 'sdl':sdl}


def sdk_complete(root):
    paths=sdk_paths(root)
    required=[paths[name] for name in ('cc','cmake','ninja')]
    required.extend([paths['sdl']/'bin/SDL2.dll',
                     paths['sdl']/'include/SDL2/SDL.h',
                     paths['sdl']/'lib/cmake/SDL2/sdl2-config.cmake'])
    return all(path.is_file() for path in required)


def prepare_dependencies(root, download=None):
    """Install pinned archives once; an interrupted/incomplete install is a miss.

    The caller holds the SDK Workspace lock. The completion marker is written
    only after all SDKs are present, so a failed download never becomes a hit.
    """
    download=download or urllib.request.urlretrieve
    expected={'format':'at1-ci-sdk-v1','dependencies':{k:list(v) for k,v in DEPS.items()}}
    marker=root/'ready.json'
    try:
        if json.loads(marker.read_text())==expected and sdk_complete(root):
            return sdk_paths(root), True
    except (OSError, ValueError):
        pass
    if root.exists():shutil.rmtree(root)
    root.mkdir(parents=True)
    for name,(url,sha) in DEPS.items():
        archive=root/(name+'.zip');download(url,archive)
        if digest(archive)!=sha:raise ValueError('dependency hash mismatch: '+name)
        unpack(archive,root/name);archive.unlink()
    if not sdk_complete(root):raise ValueError('incomplete pinned SDK installation')
    marker.write_text(json.dumps(expected,sort_keys=True)+'\n',encoding='utf-8')
    return sdk_paths(root), False


def prepare_notices(root, output, prepare):
    """Keep the verified notice collection beside SDKs, outside the artifact."""
    cache=root/notice_key()
    marker=cache/'ready.json'
    required=('LICENSE.MIT.txt','LICENSE.APACHE.txt','NOTICE.txt','source-inventory.txt')
    try:
        record=json.loads(marker.read_text())
        if record['key']==notice_key() and all((cache/name).is_file() for name in required):
            shutil.copytree(cache,output,ignore=shutil.ignore_patterns('ready.json'))
            return record['packages'], True
    except (OSError, ValueError, KeyError, TypeError):
        pass
    if cache.exists():shutil.rmtree(cache)
    count=prepare(cache)
    marker.write_text(json.dumps({'key':notice_key(),'packages':count})+'\n',encoding='utf-8')
    shutil.copytree(cache,output,ignore=shutil.ignore_patterns('ready.json'))
    return count, False

def compile_and_package(src, work, out, elf, head, sdk, workspace, jobs, timings, cache, optimization=None):
    helpers=build_helpers()
    from build_windows import bootstrap_entries,retail_aot_args,apply_api_transform,NATIVE_TRANSFORMS,NATIVE_API_TRANSFORMS,font_profile_tools,build_optimization_tools
    from native_sources import direct_native_source
    from source_tree_binding import capture
    optimization=optimization or build_optimization_tools().Optimization()
    llvm,cc,cmake,ninja,sdl=(sdk[name] for name in ('llvm','cc','cmake','ninja','sdl'))
    os.environ['PATH']=str(cc.parent)+os.pathsep+os.environ['PATH']
    started=time.perf_counter()
    runtime_source=src/'upstream/runtime'
    runtime_binding=capture(runtime_source)
    native_binding=capture(src/'native')
    font_tools=font_profile_tools()
    font_reader=Path(font_tools.READER).name
    reader_sha=native_binding['files'].get(font_reader)
    if reader_sha:
        cmake_source=(runtime_source/'CMakeLists.txt').read_text(encoding='utf-8')
        reader=direct_native_source(src,runtime_source,cmake_source,font_tools.READER)
        if digest(reader)!=reader_sha:
            raise ValueError('font profile canonical source binding mismatch')
    font_assets=font_tools.admit(src) if reader_sha else None
    runtime=workspace.source/'upstream/runtime';build=workspace.build
    cache['runtime_sources']=helpers.sync_tree(runtime_source,runtime,names=runtime_binding['files'])
    native=workspace.source/'native'
    cache['native_sources']=helpers.sync_tree(src/'native',native,names=native_binding['files'])
    cache['workspace']=str(workspace.root)
    cache['workspace_reused']=workspace.reused
    timings['source_sync']=round(time.perf_counter()-started,3)
    from build_wgpu_hal import build as build_hal, source_binding as hal_source_binding, WINDOWS_TARGET
    started=time.perf_counter()
    hal_library=build_hal(project=src,target=WINDOWS_TARGET,
                          target_dir=workspace.root/'hal-target',linker=cc,jobs=jobs)
    timings['hal']=round(time.perf_counter()-started,3)
    configure=[cmake,'-S',runtime,'-B',build,'-G','Ninja','-DCMAKE_BUILD_TYPE=Release',
               '-DCMAKE_OBJECT_PATH_MAX=160',
               '-DCMAKE_CXX_FLAGS=-ffp-contract=off','-DCMAKE_EXPORT_COMPILE_COMMANDS=ON',
               f'-DCMAKE_CXX_COMPILER={cc}',f'-DCMAKE_MAKE_PROGRAM={ninja}',
               f'-DSDL2_DIR={sdl}/lib/cmake/SDL2',f'-DAT1_HAL_LIBRARY={hal_library}',
               f'-DAT1_NATIVE_SOURCE_DIR={native}',f'-DPS2_EMBEDDED_PLAYER_SOURCE={native / "port_launcher.cpp"}',
               '-DPS2_GAME_LIB=','-DPS2_RUNTIME_LIB=']
    started=time.perf_counter()
    # Keep separate retained graphs: removing game targets from the player
    # graph can make Ninja's log compaction discard their dependency history.
    translator_build=workspace.root/'translator-build'
    translator_configure=configure.copy()
    translator_configure[translator_configure.index('-B')+1]=translator_build
    # The translator is a build tool, not part of the trained player workload.
    translator_configure.extend(build_optimization_tools().Optimization().cmake_options())
    run(*translator_configure,'-DPS2_TRANSLATOR_ONLY=ON','-DPS2_GENERATED=')
    run(cmake,'--build',translator_build,'--target','eerecomp','--parallel',jobs)
    timings['translator']=round(time.perf_counter()-started,3)
    started=time.perf_counter()
    entries=work/'entries.txt';entries.write_text(''.join(f'{v:x}\n' for v in bootstrap_entries(elf).values()))
    current=work/'raw'
    cache['translation']=helpers.translate_raw(
        translator_build/'eerecomp.exe',elf,entries,retail_aot_args(digest(elf)),current,
        lambda command: run(*command),
        cache=workspace.root/'raw-translation' if cache.get('enabled',True) else None)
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
        if stage in NATIVE_API_TRANSFORMS:
            api(stage, receipt_name, **({'desktop_modal':True} if stage in ('pointer','recipe_pointer') else {}))
        else:
            bound(stage)
    instrumentation={stage:{'script_sha256':digest(src/f'tools/instrument_{stage}_units.py'),
                            'receipt_sha256':digest(current/receipt_name)}
                     for stage,receipt_name in NATIVE_TRANSFORMS}
    timings['generation']=round(time.perf_counter()-started,3)
    started=time.perf_counter()
    cache['generated_sources']=helpers.sync_tree(current,workspace.generated)
    timings['generated_sync']=round(time.perf_counter()-started,3)
    started=time.perf_counter()
    profile_snapshot=optimization.stage_profile(workspace.root/'pgo-inputs')
    if optimization.generate is not None:optimization.generate.mkdir(parents=True,exist_ok=True)
    configure.extend(optimization.cmake_options(profile_snapshot))
    if optimization.lto=='thin':
        for name in ('llvm-ar.exe','llvm-ranlib.exe'):
            if not (cc.parent/name).is_file():raise ValueError('ThinLTO requires the matching LLVM archive tool: '+name)
        configure.extend([f'-DCMAKE_AR={cc.parent}/llvm-ar.exe',f'-DCMAKE_RANLIB={cc.parent}/llvm-ranlib.exe'])
    run(*configure,f'-DPS2_GENERATED={workspace.generated}')
    commands=json.loads((build/'compile_commands.json').read_text())
    main_commands=[c['command'] for c in commands if c['file'].replace('\\','/').endswith('/host/main.cpp')]
    if not main_commands or not all('PS2_GPU' in c and 'PS2_WINDOW' in c and 'AT1_EMBEDDED_PLAYER' in c for c in main_commands):
        raise ValueError('refusing runtime without native GPU/window/embedded entry definitions')
    run(cmake,'--build',build,'--target','ps2run','ps2windowscrashreporttest','--parallel',jobs)
    timings['compile']=round(time.perf_counter()-started,3)
    if capture(runtime_source)!=runtime_binding or capture(src/'native')!=native_binding:
        raise RuntimeError('source changed while building the staged native player')
    optimization.verify(profile_snapshot)
    if font_assets is not None and font_tools.admit(src)!=font_assets:
        raise RuntimeError('font profiles changed while building the staged native player')
    started=time.perf_counter()
    shutil.copy2(build/'ps2run.exe',out/'ArTonelico.exe');shutil.copy2(sdl/'bin/SDL2.dll',out/'SDL2.dll')
    for name in ['libc++.dll','libunwind.dll','libwinpthread-1.dll']:
        if (cc.parent/name).is_file():shutil.copy2(cc.parent/name,out/name)
    from package_port import (CAPTION_RASTERIZER_HEADER, CAPTION_RASTERIZER_NOTICE,
                              SYSTEM_DLLS, caption_rasterizer_notice, pe_imports)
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
    test_env={**os.environ,'PATH':str(cc.parent)+os.pathsep+os.environ.get('PATH','')}
    run(build/'ps2windowscrashreporttest.exe',env=test_env,timeout=10)
    os.environ['CXX']='"'+str(cc)+'"'
    for test in ['test_ci_windows_runtime.py','test_ci_wgpu_notices.py','test_native_battle_captions.py']:
        run(sys.executable,'-m','unittest','discover','-s',src/'tests','-p',test,cwd=src)
    notices=out/'notices'
    shutil.copy2(runtime/'LICENSE',notices/'runtime-LICENSE.txt')
    shutil.copy2(runtime/'runtime/src/ipu/NOTICE',notices/'ipu-NOTICE.txt')
    (notices/Path(CAPTION_RASTERIZER_NOTICE).name).write_bytes(
        caption_rasterizer_notice((src/CAPTION_RASTERIZER_HEADER).read_bytes()))
    for base,label in [(src/'licenses','project'),(llvm,'llvm')]:
        for p in base.rglob('*'):
            if p.is_file() and any(t in p.name.lower() for t in ['license','notice','copying']) and p.suffix.lower() in {'','.txt','.md'}:
                target=notices/label/p.relative_to(base);target=target.with_name(target.name+'.txt') if not target.suffix else target
                target.parent.mkdir(parents=True,exist_ok=True);shutil.copy2(p,target)
    shutil.copy2(sdl/'include/SDL2/SDL.h',notices/'SDL.h')
    (out/'BUILD-README.txt').write_text('Private CI runtime binary bundle, NOT a full PLAYER or validated release.\nAdd to a separate matching PLAYER copy, preserving its assets/config/localization. Supply your own game-data and optional exact caption catalog.\nStart ArTonelico.exe; all native producers are linked. Display options are in the in-game PC menu.\nNo game data, generated game sources, localization or private fonts/catalogs are included. No game/GPU/audio acceptance performed.\n',encoding='utf-8')
    timings['package']=round(time.perf_counter()-started,3)
    receipt={'source_sha':head,'wgpu_notice_packages':cache['notice_packages'],'build_profile':'at1-native-pc-v1','native_instrumentation':instrumentation,'entrypoint':{'format':'at1-embedded-windows-v1','public':'ArTonelico.exe'},'pe_closure':pe_closure,'dependencies':DEPS,'elf_sha256':ELF_SHA,'files':inventory(out),'tests':'Windows --help, crash reporting and portable caption/source-function fixtures; retail consumer skipped without private catalog','game_gpu_tested':False,'release':False,'jobs':jobs,'build_cache':cache,'timings_seconds':timings}
    receipt['optimization']=optimization.receipt()
    receipt['graphics']={'implementation':'at1-wgpu-hal','cargo_lock_sha256':digest(src/'native/hal/Cargo.lock'),'library_sha256':digest(hal_library),'sources':hal_source_binding(src)}
    if font_assets is not None:
        receipt['required_external_font_assets']=font_assets
    (out/'build-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
    inventory(out)
    return receipt


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    from build_windows import build_optimization_tools
    optimization_tools=build_optimization_tools()
    optimization_tools.add_arguments(ap)
    ap.add_argument('--sha');ap.add_argument('--work',type=Path);ap.add_argument('--output',type=Path)
    ap.add_argument('--cache-dir',type=Path,help='persistent SDK and compiler workspace outside work/output')
    ap.add_argument('--no-build-cache',action='store_true',help='compile in a fresh workspace; SDK downloads may still be reused')
    ap.add_argument('--jobs',type=int,help='parallel compiler jobs (default: available CPUs, bounded by memory)')
    ap.add_argument('--cache-key',action='store_true',help='print the pinned SDK/notice cache key without building')
    a=ap.parse_args()
    if a.cache_key:
        print(dependency_key()+'-'+notice_key());return 0
    optimization=optimization_tools.Optimization.from_arguments(a)
    if any(value is None for value in (a.sha,a.work,a.output)):ap.error('--sha, --work and --output are required')
    if os.name!='nt':raise RuntimeError('Requires native Windows runner')
    if not re.fullmatch('[0-9a-f]{40}',a.sha):raise ValueError('immutable lowercase commit SHA required')
    helpers=build_helpers();jobs=helpers.default_jobs(a.jobs)
    src=Path(__file__).resolve().parents[1]
    head=subprocess.check_output(['git','rev-parse','HEAD'],cwd=src,text=True).strip()
    if head!=a.sha:raise ValueError('checkout SHA mismatch')
    if subprocess.check_output(['git','status','--porcelain'],cwd=src,text=True).strip():raise ValueError('checkout must be clean')
    work=a.work.resolve();out=a.output.resolve()
    if work.exists() or out.exists() or src in work.parents or src in out.parents:raise ValueError('fresh work/output outside checkout required')
    cache_root=(a.cache_dir or Path(os.environ.get('RUNNER_TEMP',str(work.parent)))/'at1-cache').resolve()
    if (cache_root==src or src in cache_root.parents or cache_root==out or out in cache_root.parents
            or cache_root==work or work in cache_root.parents
            or cache_root in work.parents or cache_root in out.parents):
        raise ValueError('cache must be separate from checkout, work and output')
    work.mkdir(parents=True);out.mkdir(parents=True)
    elf=src/'game-data/boot.elf'
    if digest(elf)!=ELF_SHA:raise ValueError('retail ELF mismatch')
    sys.path.insert(0,str(src/'tools'))
    from ci_wgpu_notices import prepare as prepare_wgpu_notices
    from build_windows import validate_native_sources
    validate_native_sources(src/'upstream/runtime',ui_text_hooks=True,name_text_hooks=True,
                            battle_pointer_hooks=True,texture_label_hooks=True)
    total_started=time.perf_counter();started=total_started;timings={};cache={'enabled':not a.no_build_cache}
    (out/'notices').mkdir()
    with helpers.Workspace(cache_root/'sdk',{'dependencies':dependency_key()}) as sdk_workspace:
        sdk,cache['sdk_hit']=prepare_dependencies(sdk_workspace.root/'packages')
        count,cache['notices_hit']=prepare_notices(sdk_workspace.root/'notices',out/'notices/wgpu',prepare_wgpu_notices)
        cache['notice_packages']=count
        timings['sdk_lock_wait']=round(sdk_workspace.wait_seconds,3)
    timings['sdk_and_notices']=round(time.perf_counter()-started,3)
    identity={'profile':'at1-ci-native-v1','sdk':str(sdk['llvm'].parent),'dependencies':dependency_key(),
              'compiler':digest(sdk['cc']),'cmake':digest(sdk['cmake']),'ninja':digest(sdk['ninja']),
              'flags':'Release;-ffp-contract=off'}
    identity.update(optimization.cache_identity())
    builds=work/'cold-build' if a.no_build_cache else cache_root/'builds'
    print(f"[build] {jobs} compiler jobs; SDK cache {'hit' if cache['sdk_hit'] else 'miss'}",flush=True)
    with helpers.Workspace(builds,identity) as workspace:
        timings['build_lock_wait']=round(workspace.wait_seconds,3)
        receipt=compile_and_package(src,work,out,elf,head,sdk,workspace,jobs,timings,cache,optimization)
    timings['total']=round(time.perf_counter()-total_started,3)
    (out/'build-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
    print('[build] timings: '+json.dumps(timings,sort_keys=True),flush=True)
    return 0


if __name__=='__main__':raise SystemExit(main())
