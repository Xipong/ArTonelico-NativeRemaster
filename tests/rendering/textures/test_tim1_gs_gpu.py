"""Opt-in actual compute GS acceptance; OpenGL seam is explicitly test-only."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import hashlib
import os
import subprocess
import pytest
from test_native_animation_timing import ROOT, PakReader, root_files, ar, asset_registry, resource_profile

def test_real_tim1_compute_gs(tmp_path):
    include=os.environ.get('AT1_WGPU_INCLUDE')
    library=os.environ.get('AT1_WGPU_LIBRARY')
    if not include or not library:pytest.skip('requires explicit wgpu native headers and shared library')
    include,library=Path(include).resolve(),Path(library).resolve()
    assert (include/'webgpu/wgpu.h').is_file() and library.is_file()
    backend=os.environ.get('AT1_TIM1_GPU_TEST_BACKEND','production')
    assert backend in ('production','opengl')
    inputs=[os.environ.get(k) for k in ('AT1_ELF','AT1_ANIMATION_PAK')]
    if not all(inputs):pytest.skip('requires private pinned ELF, original AOT and disc.at1pak')
    elf,pak_path=map(Path,inputs);data=elf.read_bytes();profile=resource_profile.load_profile();resource_profile.validate_elf(data,profile)
    pak=PakReader(pak_path)
    try:
        assert pak.logical_bytes==3783163904 and pak.source_sha256=='e35baa27f64b60f05e9abb532b89fce19aedc1a3466c0d5329c77359bcc8cb0e'
        files=root_files(pak);at,n,d=files['SLPS_256.04'];assert not d and pak.read(at,n)==data
        base,size,d=files['RPK.BIN'];assert not d
        roots=ar.read_elf_index(data,size)
        rows=[x for x in asset_registry.fp_tables(data,roots,profile) if x[1].name=='fpack/B01.fp'];assert len(rows)==1
        _,root,_,_,members=rows[0];packed=pak.read(base+root.sector*2048,root.size)
        assert hashlib.sha256(packed).hexdigest()=='8c302ac759073311d8482500670dbe7de5d2b523aa7bd8d9677a310e1b13e8a2'
        paths=[]
        for m in members:
            if m.name.endswith('.tim.lzr'):
                decoded=ar.decompress_lzr(packed[m.sector*2048:m.sector*2048+m.size],maximum_size=1<<20)
                p=tmp_path/Path(m.name).name.removesuffix('.lzr');p.write_bytes(decoded);paths.append(p)
        assert sorted(p.name for p in paths)==[f'b01_{i:02d}.tim' for i in range(1,6)]
    finally:pak.close()


    runtime=ROOT/'upstream/runtime/runtime';gpu=runtime/'src/gs/gpu'
    source=(runtime/'src/gs/gif.cpp').read_text()
    begin=source.index('struct Path {');end=source.index('// In the path argument',begin)
    (tmp_path/'gif_walk.inc').write_text(source[begin:end])
    # The sole policy seam changes the no-explicit-backend instance mask in the
    # test translation unit. Never edit production backend policy or shader.
    gpu_cpp=(gpu/'gpu.cpp').read_text()
    if backend=='opengl':assert gpu_cpp.count('WGPUInstanceBackend_Primary')==1
    seam=('#include <webgpu/wgpu.h>\n#define WGPUInstanceBackend_Primary WGPUInstanceBackend_GL\n' if backend=='opengl' else '')
    seam+='#include "'+str((gpu/'gpu.cpp').resolve())+'"\n'
    if backend=='opengl':seam+='#undef WGPUInstanceBackend_Primary\n'
    (tmp_path/'adapter.cpp').write_text(seam)
    shader_sources=[]
    for symbol,name in [('kGsShader','gs.wgsl'),('kBlitShader','blit.wgsl')]:
        text=(gpu/name).read_text();assert ')TIM1_SHADER"' not in text
        shader_sources.append('extern const char '+symbol+'[]=R"TIM1_SHADER('+text+')TIM1_SHADER";')
    (tmp_path/'shaders.cpp').write_text('\n'.join(shader_sources))
    exe=tmp_path/'tim1-gpu'
    sources=[ROOT/'tests/rendering/textures/tim1_gs_gpu.cpp',ROOT/'tests/tim1_gs_gpu_boundaries.cpp',tmp_path/'adapter.cpp',tmp_path/'shaders.cpp',runtime/'src/gs/gs.cpp']
    sources += [gpu/(name+'.cpp') for name in ('hwdraw','hwstat','tiles','at1_hd_textures')]
    subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O0','-mavx2','-DPS2_GPU',
        '-ffunction-sections','-fdata-sections','-I'+str(tmp_path),'-I'+str(include),
        '-I'+str(ROOT/'native'),'-I'+str(runtime/'include'),'-I'+str(runtime/'src'),
        *map(str,sources),'-Wl,--gc-sections',str(library),'-pthread','-o',str(exe)],check=True)
    env={k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env.update(PS2_GS='gpu',PS2_SCALE='1',PS2_GPU_SUBMIT_THREAD='0',PS2_TILE_THREAD='0')
    env['LD_LIBRARY_PATH']=str(library.parent)+os.pathsep+env.get('LD_LIBRARY_PATH','')
    # Any missing adapter or pipeline is a failure, never a CPU success/skip.
    for path in paths:
        run=subprocess.run([str(exe),str(path)],check=True,env=env,capture_output=True,text=True)
        assert 'PASS actual compute upload/CLUT/raster/readback' in run.stdout
        assert '[gpu]' in run.stderr and 'software renderer' not in run.stderr
        assert 'result=error' not in run.stderr and 'Validation Error' not in run.stderr
        print(run.stderr);print(run.stdout)
