#!/usr/bin/env python3
"""Read back resident world geometry across viewport ratios and indexed materials."""
import argparse
import hashlib,json,os,subprocess,sys
from pathlib import Path
# Keep the shared scene harness at its current owner; use it from the nested runner.
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from native_renderer_build import build_painter
from vulkan_test_support import G

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--work-dir',type=Path,required=True)
    a=p.parse_args();obj=a.work_dir.resolve();obj.mkdir(parents=True,exist_ok=True)
    from vulkan_fixture import library_path, HEADERS
    source = G / 'gpu.cpp'
    binary = build_painter(obj / 'native-geometry', Path(__file__).with_name('native_geometry_vulkan.cpp'),
                           library_path(), HEADERS, flags=('-O1', '-DAT1_NATIVE_VULKAN_WITH_RENDERER'))
    env={k:v for k,v in os.environ.items() if not k.startswith(('PS2_','AT1_'))}
    env.update(PS2_SCALE='1',AT1_TEST_SOFTWARE_ADAPTER='1',PS2_TILE_THREAD='0',
        LIBGL_ALWAYS_SOFTWARE='1',EGL_PLATFORM='surfaceless',XDG_RUNTIME_DIR=str(obj),XDG_CACHE_HOME=str(obj/'cache'))
    run=subprocess.run([str(binary),str(obj)],capture_output=True,text=True,env=env,timeout=180)
    print(run.stdout,flush=True);print(run.stderr,flush=True)
    result={'scope':__doc__,'backend':'vulkan','exit':run.returncode,'output':run.stdout+run.stderr,
        'gpu_source_sha256':hashlib.sha256(source.read_bytes()).hexdigest()}
    (obj/'result.json').write_text(json.dumps(result,indent=2)+'\n')
    if run.returncode or 'Validation Error' in run.stderr:raise RuntimeError('resident world Vulkan pixel gate failed')

if __name__=='__main__':main()
