#!/usr/bin/env python3
"""Read back resident world geometry across viewport ratios and indexed materials."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib,json,os,shlex,subprocess,sys
from pathlib import Path
# Keep the shared scene harness at its current owner; use it from the nested runner.
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from vulkan_test_support import G,R,ROOT,painter_sources

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--work-dir',type=Path,required=True)
    p.add_argument('--backend',choices=('vulkan',),default='vulkan')
    a=p.parse_args();obj=a.work_dir.resolve();obj.mkdir(parents=True,exist_ok=True)
    from hal_test_support import library_path, HEADERS
    lib=library_path();resources=lib.parent
    source=(G/'gpu.cpp').read_text();native=source
    (obj/'geometry_gpu.cpp').write_text(native)
    sources=[Path(__file__).resolve().with_name('native_geometry_vulkan.cpp'),*painter_sources(obj),G/'authored_painter.cpp',
        *(R.parent/'engine'/name for name in ('vulkan_scene.cpp','material_pipeline.cpp','texture_resource_manager.cpp','vulkan_effect.cpp','scene_renderer.cpp','hse_geometry.cpp'))]
    # This fixture supplies explicit material sources for both GS contexts.
    boundaries=obj/'boundaries.cpp'
    boundaries.write_text('#define AT1_NATIVE_VULKAN_WITH_RENDERER\n'+boundaries.read_text())
    cxx=shlex.split(os.getenv('CXX','clang++'))
    flags=['-std=c++20','-O1','-ffp-contract=off','-DPS2_GPU','-ffunction-sections','-fdata-sections','-pthread',
        *('-I'+str(q) for q in (obj,G,R/'src',R/'include',R.parent/'engine/include',ROOT/'native',HEADERS))]
    def compile(src):
        dest=obj/(src.stem+'.o')
        subprocess.run([*cxx,*flags,'-c',str(src),'-o',str(dest)],check=True,timeout=180)
        return str(dest)
    with ThreadPoolExecutor(3) as pool:objects=list(pool.map(compile,sources))
    binary=obj/'native-geometry'
    subprocess.run([*cxx,*objects,'-Wl,--gc-sections','-pthread',str(lib),'-Wl,-rpath,'+str(resources),'-o',str(binary)],check=True,timeout=120)
    env={k:v for k,v in os.environ.items() if not k.startswith(('PS2_','AT1_'))}
    env.update(PS2_SCALE='1',AT1_TEST_SOFTWARE_ADAPTER='1',PS2_GPU_SUBMIT_THREAD='0',PS2_TILE_THREAD='0',
        LIBGL_ALWAYS_SOFTWARE='1',EGL_PLATFORM='surfaceless',XDG_RUNTIME_DIR=str(obj),XDG_CACHE_HOME=str(obj/'cache'))
    if a.backend=='vulkan':env['PS2_GPU_BACKEND']='vulkan'
    run=subprocess.run([str(binary),str(obj)],capture_output=True,text=True,env=env,timeout=180)
    print(run.stdout,flush=True);print(run.stderr,flush=True)
    result={'scope':__doc__,'backend':a.backend,'exit':run.returncode,'output':run.stdout+run.stderr,
        'gpu_source_sha256':hashlib.sha256(source.encode()).hexdigest()}
    (obj/'result.json').write_text(json.dumps(result,indent=2)+'\n')
    if run.returncode or 'Validation Error' in run.stderr:raise RuntimeError('resident world Vulkan pixel gate failed')

if __name__=='__main__':main()
