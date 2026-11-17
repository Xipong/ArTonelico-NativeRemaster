"""Opt-in actual source HSE state through CPU and compute GS. Private inputs only."""
import os, subprocess, struct
from pathlib import Path
import pytest
from test_native_hse_state import test_hse_state as prepare_state, ROOT


def read_capture(path):
    with path.open('rb') as stream:data=stream.read((1<<20)+1)
    if not data or len(data)>1<<20 or len(data)%4:raise ValueError('capture bound')
    words=struct.unpack('<%dI'%(len(data)//4),data);at=0
    def word():
        nonlocal at
        if at>=len(words):raise ValueError('truncated capture')
        value=words[at];at+=1;return value
    def block():
        nonlocal at
        count=word()
        if count>len(words)-at:raise ValueError('truncated block')
        value=words[at:at+count];at+=count;return value
    if word()!=2:raise ValueError('two owned submissions required')
    result=[]
    for expected in (5,1):
        count=word()
        if count!=expected:raise ValueError('command scope')
        commands=[tuple(word() for _ in range(5)) for _ in range(count)]
        params=block();arena=block();count=word()
        if count>16:raise ValueError('cache bound')
        writes=[(word(),block()) for _ in range(count)]
        result.append((commands,params,arena,writes))
    if at!=len(words):raise ValueError('trailing capture')
    return result

def pair_primitives(a,b):
    for frame in (a,b):
        commands,p,arena,_=frame
        if len(p)!=320 or [c[0] for c in commands]!=[0,3,0,3,5] or commands[-1][3:]!=(4,0):raise ValueError('command scope')
        if p[257]+364!=len(arena) or not p[258]<p[256]<p[257] or p[261:263]!=(0,0) or p[265:267]!=(0xffffffff,0xffffffff):raise ValueError('raster layout')
        if commands[-1][1:3]!=(min(p[259],1024),(p[259]+1023)//1024):raise ValueError('dispatch scope')
    if a[0][:-1]!=b[0][:-1] or a[3]!=b[3]:raise ValueError('upload/cache changes')
    if any(x!=y for i,(x,y) in enumerate(zip(a[1],b[1])) if i not in (257,259,260)):raise ValueError('state changes')
    prefix=a[1][256]
    if a[2][:prefix]!=b[2][:prefix]:raise ValueError('texture/setup changes')
    return a[2][a[1][257]:],b[2][b[1][257]:]

def test_hse_gpu_occlusion(tmp_path):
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
    seam+='\n#include \"'+str((ROOT/'tests/hse_gpu_occlusion_fixture.inc').resolve())+'\"\n'
    (tmp_path/'adapter.cpp').write_text(seam)
    shader_sources=[]
    for symbol,name in [('kGsShader','gs.wgsl'),('kBlitShader','blit.wgsl')]:
        text=(gpu/name).read_text();assert ')TIM1_SHADER"' not in text
        shader_sources.append('extern const char '+symbol+'[]=R"TIM1_SHADER('+text+')TIM1_SHADER";')
    (tmp_path/'shaders.cpp').write_text('\n'.join(shader_sources))
    common=[ROOT/'tests/hse_occlusion_replay.cpp', ROOT/'tests/tim1_gs_gpu_boundaries.cpp', runtime/'src/gs/gs.cpp',runtime/'src/gs/raster.cpp']
    env={k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env.update(PS2_GS='gpu',PS2_SCALE='1',PS2_GPU_SUBMIT_THREAD='0',PS2_TILE_THREAD='0',PS2_GPU_REPLAY_VERIFY='2')
    env['LD_LIBRARY_PATH']=str(library.parent)+os.pathsep+env.get('LD_LIBRARY_PATH','')
    outputs={}
    for mode in ('cpu','gpu'):
        sources=list(common);options=[]
        if mode=='gpu':
            sources += [tmp_path/'adapter.cpp',tmp_path/'shaders.cpp']+[gpu/(n+'.cpp') for n in ('hwdraw','hwcache','hwstat','tiles','at1_hd_textures')]
            options=['-DPS2_GPU','-DHSE_GPU',str(library)]
        exe=tmp_path/('replay-'+mode)
        subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O0','-mavx2','-ffunction-sections','-fdata-sections','-I'+str(tmp_path),'-I'+str(include),'-I'+str(ROOT/'native'),'-I'+str(runtime/'include'),'-I'+str(runtime/'src'),*map(str,sources),*options,'-Wl,--gc-sections','-pthread','-o',str(exe)],check=True)
        for x in (320,321,322):
            output=tmp_path/f'{mode}-{x}.rgba'
            runenv=dict(env)
            runenv['AT1_PRIVATE_BEFORE_FOREGROUND']=str(tmp_path/f'{mode}-{x}-before.rgba')
            if mode=='gpu':runenv['AT1_PRIVATE_GPU_CAPTURE']=str(tmp_path/f'capture-{x}.bin')
            run=subprocess.run([str(exe),str(tmp_path/f'hse-{x}.gif'),str(output)],check=True,env=runenv,capture_output=True,text=True)
            if mode=='gpu':
                assert '[gpu]' in run.stderr and 'Validation Error' not in run.stderr
                assert 'fixed-command reraster MATCH; mismatch-bindings=0x0 live-mutated=0x0' in run.stderr
            print(run.stderr);print(run.stdout)
            data=output.read_bytes();assert len(data)==640*448*4
            outputs[mode,x]=data
    for x in (320,321,322):assert outputs['cpu',x]==outputs['gpu',x]
    assert outputs['gpu',320]!=outputs['gpu',321]!=outputs['gpu',322]
    left=read_capture(tmp_path/'capture-320.bin');right=read_capture(tmp_path/'capture-322.bin')
    assert left[1]==right[1], "foreground commands must be identical"
    left,right=left[0],right[0]
    a,b=pair_primitives(left,right)
    bad=(right[0],right[1],list(right[2]),right[3]);bad[2][0]^=1
    with pytest.raises(ValueError):pair_primitives(left,bad)
    pair=tmp_path/'pair.bin';pair.write_bytes(struct.pack('<728I',*a,*b))
    sample=tmp_path/'sample.rgba';original=tmp_path/'original-after.rgba'
    env.update(AT1_PRIVATE_GPU_PAIR=str(pair),AT1_PRIVATE_GPU_SAMPLE=str(sample))
    run=subprocess.run([str(tmp_path/'replay-gpu'),str(tmp_path/'hse-320.gif'),str(original)],check=True,env=env,capture_output=True,text=True)
    assert 'isolated midpoint sprite replay: live bindings unchanged' in run.stderr
    assert 'fixed-command reraster MATCH; mismatch-bindings=0x0 live-mutated=0x0' in run.stderr
    assert sample.read_bytes()==outputs['cpu',321]==outputs['gpu',321]
    assert original.read_bytes()==outputs['gpu',320]
    before=(tmp_path/'cpu-321-before.rgba').read_bytes()
    assert len(before)==10*200*4 and before==(tmp_path/'gpu-321-before.rgba').read_bytes()
    covered=sum(p not in (0x80403020,0x80d040c0) for p in struct.unpack('<2000I',before))
    assert covered>0, 'foreground must actually occlude real actor pixels'
    print('real actor pixels covered by foreground:',covered)
    middle=sample.read_bytes(); first=outputs['gpu',320]
    pixels=struct.unpack('<%dI'%(640*448),middle)
    assert all(pixels[y*640+x]==0x80d040c0 for y in range(160,360) for x in range(316,326))
    # Real source movement exposes background where the original actor was.
    old=struct.unpack('<%dI'%(640*448),first)
    exposed=[i for i,(a,b) in enumerate(zip(old,pixels)) if a!=0x80403020 and b==0x80403020]
    assert exposed, 'must witness restored background, not an actor overlay'
    print('exposed original-actor pixels restored to background:',len(exposed))
    print(run.stderr);print('PASS isolated GPU midpoint equals original source middle; live bindings unchanged')
