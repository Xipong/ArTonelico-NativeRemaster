#!/usr/bin/env python3
"""Real native-command WGPU/HW pixel gate; controlled shapes, no gameplay/present/perf claim."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib,json,os,shlex,subprocess,sys
from pathlib import Path
# Keep the shared scene harness at its current owner; use it from the nested runner.
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from run_pc_scene_wgpu import G,R,ROOT,painter_sources

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--work-dir',type=Path,required=True)
    p.add_argument('--wgpu-root',type=Path,required=True,help='Python wgpu package directory')
    p.add_argument('--backend',choices=('vulkan','opengl'),default='vulkan')
    a=p.parse_args();obj=a.work_dir.resolve();obj.mkdir(parents=True,exist_ok=True)
    resources=(a.wgpu_root/'resources').resolve();lib=resources/'libwgpu_native-release.so'
    include=obj/'include/webgpu';include.mkdir(parents=True,exist_ok=True)
    for name in ('wgpu.h','webgpu.h'):(include/name).write_bytes((resources/name).read_bytes())
    source=(G/'gpu.cpp').read_text();native=source
    if a.backend=='opengl':
        needle='else order.push_back({WGPUInstanceBackend_Primary, "the best API"});'
        assert source.count(needle)==1
        # Only the no-window test's adapter choice differs. No draw, material,
        # projection, clipping or shader operation is changed in this fixture.
        native=source.replace(needle,'else order.push_back({WGPUInstanceBackend_GL, "test OpenGL adapter"});')
    (obj/'geometry_gpu.cpp').write_text(native)
    sources=[Path(__file__).resolve().with_name('native_geometry_wgpu.cpp'),*painter_sources(obj)[1:],G/'authored_painter.cpp',
        *(R.parent/'engine'/name for name in ('wgpu_scene.cpp','material_pipeline.cpp','texture_resource_manager.cpp','wgpu_effect.cpp','scene_renderer.cpp','hse_geometry.cpp'))]
    cxx=shlex.split(os.getenv('CXX','clang++'))
    flags=['-std=c++20','-O1','-ffp-contract=off','-DPS2_GPU','-ffunction-sections','-fdata-sections','-pthread',
        *('-I'+str(q) for q in (obj,G,R/'src',R/'include',R.parent/'engine/include',ROOT/'native',include.parent))]
    def compile(src):
        dest=obj/(src.stem+'.o')
        subprocess.run([*cxx,*flags,'-c',str(src),'-o',str(dest)],check=True,timeout=180)
        return str(dest)
    with ThreadPoolExecutor(3) as pool:objects=list(pool.map(compile,sources))
    binary=obj/'native-geometry'
    subprocess.run([*cxx,*objects,'-Wl,--gc-sections','-pthread',str(lib),'-Wl,-rpath,'+str(resources),'-o',str(binary)],check=True,timeout=120)
    env={k:v for k,v in os.environ.items() if not k.startswith(('PS2_','AT1_'))}
    env.update(PS2_SCALE='1',PS2_GPU_FALLBACK='1',PS2_GPU_SUBMIT_THREAD='0',PS2_TILE_THREAD='0',
        LIBGL_ALWAYS_SOFTWARE='1',EGL_PLATFORM='surfaceless',XDG_RUNTIME_DIR=str(obj),XDG_CACHE_HOME=str(obj/'cache'))
    if a.backend=='vulkan':env['PS2_GPU_BACKEND']='vulkan'
    run=subprocess.run([str(binary),str(obj)],capture_output=True,text=True,env=env,timeout=180)
    print(run.stdout,flush=True);print(run.stderr,flush=True)
    result={'scope':__doc__,'backend':a.backend,'exit':run.returncode,'output':run.stdout+run.stderr,
        'gpu_source_sha256':hashlib.sha256(source.encode()).hexdigest(),
        'native_adapter_only_override':a.backend=='opengl'}
    (obj/'result.json').write_text(json.dumps(result,indent=2)+'\n')
    if run.returncode or 'Validation Error' in run.stderr:raise RuntimeError('native command WGPU pixel gate failed')

if __name__=='__main__':main()
