"""Opt-in actual source HSE state through CPU and compute GS. Private inputs only."""
import os, subprocess
from pathlib import Path
import pytest
from test_native_hse_sequence import test_real_sequence_source as prepare_sequence, ROOT
from test_native_hse_state import test_hse_state as prepare_pose

def replay(tmp_path, prepare_state, input_prefix, frames, *, exact_state=False):
    include=os.environ.get('AT1_WGPU_INCLUDE');library=os.environ.get('AT1_WGPU_LIBRARY')
    if not include or not library:pytest.skip('requires explicit wgpu headers/library')
    include,library=Path(include).resolve(),Path(library).resolve()
    backend=os.environ.get('AT1_TIM1_GPU_TEST_BACKEND','production')
    assert backend in ('production','opengl')
    prepare_state(tmp_path)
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
    common=[ROOT/'tests/rendering/effects/hse_sequence_replay.cpp', ROOT/'tests/tim1_gs_gpu_boundaries.cpp', runtime/'src/gs/gs.cpp']
    env={k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env.update(PS2_GS='gpu',PS2_SCALE='1',PS2_GPU_SUBMIT_THREAD='0',PS2_TILE_THREAD='0')
    env['LD_LIBRARY_PATH']=str(library.parent)+os.pathsep+env.get('LD_LIBRARY_PATH','')
    outputs={}
    for mode in ('cpu','gpu'):
        sources=list(common);options=[]
        if mode=='gpu':
            sources += [tmp_path/'adapter.cpp',tmp_path/'shaders.cpp']+[gpu/(n+'.cpp') for n in ('hwdraw','hwstat','tiles','at1_hd_textures')]
            options=['-DPS2_GPU','-DHSE_GPU',str(library)]
        if exact_state:
            options.append('-DHSE_EXACT_STATE_SPRITES')
        exe=tmp_path/('replay-'+mode)
        subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O0','-mavx2','-ffunction-sections','-fdata-sections','-I'+str(tmp_path),'-I'+str(include),'-I'+str(ROOT/'native'),'-I'+str(runtime/'include'),'-I'+str(runtime/'src'),*map(str,sources),*options,'-Wl,--gc-sections','-pthread','-o',str(exe)],check=True)
        for x in frames:
            output=tmp_path/f'{mode}-{x}.rgba'
            run=subprocess.run([str(exe),str(tmp_path/f'{input_prefix}-{x}.gif'),str(output)],check=True,env=env,capture_output=True,text=True)
            if mode=='gpu':assert '[gpu]' in run.stderr and 'Validation Error' not in run.stderr
            print(run.stderr);print(run.stdout)
            data=output.read_bytes();assert len(data)==640*448*4
            outputs[mode,x]=data
    for x in frames:
        assert outputs['cpu',x]==outputs['gpu',x]
    return outputs


def test_hse_sequence_cpu_compute_parity(tmp_path):
    frames = range(9)
    outputs = replay(tmp_path, prepare_sequence, 'sequence', frames)
    assert len({outputs['gpu',x] for x in frames})>1


def test_hse_cpu_compute_parity(tmp_path):
    outputs = replay(tmp_path, prepare_pose, 'hse', (320,321,322,'midpoint'), exact_state=True)
    assert outputs['gpu',320]!=outputs['gpu',321]!=outputs['gpu',322]
    assert outputs["gpu","midpoint"]==outputs["gpu",321]
