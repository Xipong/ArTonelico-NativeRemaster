#!/usr/bin/env python3
"""Offscreen GS replay for source-bound retail movies (no OS surface or game launch)."""
from argparse import ArgumentParser
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys

import numpy as np

from gs_date24_native import function

ROOT = Path(__file__).resolve().parents[1]
R = ROOT / 'upstream/runtime/runtime'
G = R / 'src/gs/gpu'
TEST = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / 'tools'))
import inspect_movie_strip_sources as retail  # pyright: ignore[reportMissingImports]


W, H, OW, OH = 640, 448, 1365, 767
MOVIES = {
    35: ('movie/AT_OP01.sfd', W, H, 84, 'bab59780df3ed15fe3a106a5b3e494b88ae01ffd1df5c17078067e8ae70fc769'),
    41: ('movie/AT_OP02.sfd', W, H, 84, '6010c92214fd3f8209405c989f8b087706787972772d3e60fc6e12e3a3c060'),
    42: ('movie/csl/MLV1.sfd', W, H, 84, 'fbf7697ffc68b59d91865dff5ef997d4dd6677b08d8d0a44a99c053b1b60161c'),
    72: ('movie/cs/OSV1.sfd', W, H, 84, '117bd4cd8ab5507539b3cd3ca07ea2c1825b89299ad7e3de5231aeb6fdf46e81'),
    85: ('movie/op/OP_roll1.sfd', 320, 224, 84, '6a102f2dd6ff0ae89cb846ab9d0a17734ee51607004b7e29277144c0836f2f9a'),
    86: ('movie/op/OP_roll2.sfd', 320, 224, 84, '5364636f58c8887ee138b70ff6c445427ad4f885f287b8633673532e65ea7464'),
    87: ('movie/op/OP_roll3.sfd', 320, 224, 84, '6a898dfffce5889756346af5efaaafd33da9c508e7bedcd1381a35d646e111e3'),
    88: ('movie/op/OP_roll4.sfd', 320, 224, 84, '0446eb885977d376e2e09bd17ef95662e501a046ca527301a0b14c193066494d'),
    89: ('movie/op/OP_roll5.sfd', 320, 224, 84, 'f9c213ca0f8a8b92a0988c77f274380108dc6e5f50a74ac01d3248e5119247e9'),
    90: ('movie/op/OP_roll6.sfd', 320, 224, 84, '89164703d52955d846a3b843b6322f3af5dfcc937de46e69cceb2c55718f6728'),
    91: ('movie/op/OP_roll7.sfd', 320, 224, 84, '5c14d69a6d47d853ed8511213bce050773ce588924743eb1013b315a3a5461a7'),
    92: ('movie/op/M000_010.sfd', 320, 224, 84, '1061e4f5ab2ad4e1e970c05d20a2c229dbce459d9bf962518fd036a98acb5779'),
    94: ('movie/ed/ending20.sfd', W, H, 240, 'be22764f602ab8c5853027988151f151d4bb2d79751cae3c97d2ccf69c02d1b4'),
    95: ('movie/ed/ending31.sfd', W, H, 240, '02590776d4993d850521f88d8749011bfdd44b1e372fe3e444ceff81cd24833a'),
    96: ('movie/ed/ending34.sfd', W, H, 420, '6aa8ff6e0e1d25d4a6ebf0c1aac879ab1cca7a45178a488a93d988bd83ce6721'),
    97: ('movie/event/syu_OP.sfd', W, H, 720, 'd317111739c8672e06eecb6b183ae0c279a0b620ed3dab3ea3ea3884126db9cd'),
    98: ('movie/event/syu_OP2.sfd', W, H, 420, '4fdc4b4b0616b876bf0c0bac0ae74d7842fc9eed31a6b809ae932e158f03568f'),
    101: ('movie/op0B.sfd', W, H, 144, 'a55a87b7b77f1a4e182e08d7803912eb255e5e43a2ba443acc239687a959f50f'),
}
AOT_SHA = '793cd929ef03f316d8622248045afe0a0c3c2207938d8ccceaf859ec432820e2'


def fixture(args):
    raw = args.elf.read_bytes()
    witness = retail.inspect(raw)
    movie, = (m for m in witness['movies'] if m['record'] == args.record)
    path, iw, ih, _, sfd_sha = MOVIES[args.record]
    scale = W // iw
    elf = retail.ElfImage(raw, 0x2000000)
    assert movie['name'] == path and movie['decoded_size'] == [iw, ih]
    assert movie['scale'] == [scale, scale] and movie['strip_count'] == iw // 16 and witness['gif_prim'] == '0x156'
    # Bind the producer seam and the exact original register-to-object flow,
    # including ready-only draw and the original GIF call reachable at the hook.
    aot = args.unit.read_bytes()
    assert retail.sha(aot) == AOT_SHA
    for label, statement in (
        ('L_0014D3D0:', 'c.r[29].w[0] - 160u'),
        ('L_0014D5D8:', 'c.r[29].w[0] - 16u'),
        ('L_0014D554:', '0x0014D55Cu'),
        ('L_0014CE94:', 'goto L_0014CED0'),
        ('L_0014D02C:', '0x0014D034u'),
    ):
        _, body = aot.split(('\n'+label+'\n').encode())
        assert statement.encode() in body.split(b'\nL_', 1)[0]
    table = elf.read(retail.TABLE+args.record*20, 20)
    name = elf.read(struct.unpack_from('<I', table)[0],24)
    desc = bytearray()
    for row in movie['strips']:
        assert row['material'] == 6 and row['rgba'] == [128] * 4
        d = [0]*21
        d[:4], d[20] = row['rgba'], row['material']
        for dst, xy, uv in zip((0,8),row['xy16'],row['uv16']):
            d[4+dst:6+dst] = uv
            d[8+dst:10+dst] = [xy[0]+1728*16,xy[1]+1824*16]
        desc.extend(struct.pack('<21I',*d))
    with args.sfd.open('rb') as stream:
        assert hashlib.file_digest(stream,'sha256').hexdigest() == sfd_sha, 'incorrect retail SFD'
    header = retail.sequence(args.sfd)
    assert (header['width'],header['height']) == (iw,ih)
    yuv = subprocess.check_output(['ffmpeg','-v','error','-threads','1','-i',str(args.sfd),'-map','0:v:0',
        '-vf',f'select=eq(n\\,{args.frame})','-frames:v','1','-fps_mode','passthrough',
        '-pix_fmt','yuv420p','-f','rawvideo','-'],timeout=45)
    assert len(yuv) == iw*ih*3//2, 'FFmpeg did not return the selected frame at its authored size'
    (args.work_dir/'source.bin').write_bytes(struct.pack('<I',args.record)+table+name+desc+yuv)
    planes = np.split(np.frombuffer(yuv,np.uint8),(iw*ih,iw*ih*5//4))
    return {'elf_sha256': witness['elf_sha256'], 'aot_sha256': AOT_SHA, 'record': args.record,
            'movie': path, 'decoded_size': [iw,ih], 'strip_count': movie['strip_count'],
            'strip_dst_width': 16*scale, 'uv_phase_16ths': movie['strips'][0]['uv16'][0],
            'descriptor_sha256': retail.sha(desc), 'sfd_sha256': sfd_sha,
            'frame_index_ffmpeg': args.frame, 'yuv_sha256': retail.sha(yuv),
            'nonneutral_chroma_samples': {k:int(np.count_nonzero(p!=128)) for k,p in zip(('Cb','Cr'),planes[1:])},
            'pixel_input': 'FFmpeg MPEG-1 yuv420p; production IPU CSC (thresholds zero); reconstructed decoder object'}, planes


def build(args):
    obj=args.work_dir
    # Freeze the exact concurrently edited renderer/producer inputs for this
    # executable, not a copy of the tree or a claim about later title edits.
    shadow=obj/'bound'
    own_sources=[TEST/'fmv_whole_frame_wgpu.cpp',R/'include/at1_fmv_frame.hpp', ROOT/'native/at1_fmv_subtitles.hpp',
                 G.parent/'at1_fmv_whole_frame.hpp',G.parent/'at1_fmv_transaction.hpp']
    native_sources=[G/(name+'.cpp') for name in ('hwdraw','hwstat','at1_hd_textures','authored_painter')]
    engine=R.parent/'engine'
    native_sources += [engine/name for name in ('wgpu_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp','wgpu_effect.cpp', 'scene_renderer.cpp','hse_geometry.cpp', 'scene_motion.cpp', 'wgpu_scene_playback.cpp', 'motion_presenter.cpp')]
    shaders=(('kHwShader','hwdraw.wgsl'),('kSourceMemoryShader','source_memory.wgsl'),('kBlitShader','blit.wgsl'),('kWindowUiShader','window_ui.wgsl'))
    headers=[G/name for name in ('gpu.hpp','hwdraw.hpp','sprite_texture_bounds.hpp','native_memory_bridge.hpp',
                                'native_texture_cache.hpp','native_texture_overlay.hpp')]
    headers += [R/'include/at1_title_backdrop.hpp', R/'include/at1_scene_camera.hpp', R/'include/ps2/fpu.hpp']
    headers += sorted((engine/'include/at1').glob('*.hpp'))
    paths=[*own_sources,*native_sources,*headers,G/'gpu.cpp',G.parent/'gs.cpp',R/'src/ipu/ipu.cpp',
           *(G/name for _,name in shaders)]
    bound={p:p.read_bytes() for p in paths}
    assert all(p.read_bytes()==b for p,b in bound.items()), 'renderer changed while taking fixture snapshot'

    def local(p):
        return shadow/p.relative_to(ROOT)

    for p,b in bound.items():
        target=local(p)
        target.parent.mkdir(parents=True,exist_ok=True)
        if p.suffix=='.hpp':
            # Relative includes and normal include paths must reach the same
            # header identity, including headers guarded by #pragma once.
            if target.is_symlink():
                target.unlink()
            target.symlink_to(p)
        else:
            target.write_bytes(b)
    scale=getattr(args,'internal_scale',1)
    if scale!=1:
        # The public headless initializer deliberately has no scale knob.
        # Set only its initial grid in the private compiler copy; allocation,
        # swizzle, pipelines and every subsequent renderer command are real.
        gpu=G/'gpu.cpp'
        marker=b'int requested_scale = 1;'
        assert bound[gpu].count(marker)==1
        local(gpu).write_bytes(bound[gpu].replace(marker,f'int requested_scale = {scale};'.encode()))
    bindings=(TEST/'tim1_gs_gpu_boundaries.cpp').read_text().split('// Experimental hardware raster route')[0]
    bindings+='\nnamespace ps2 { unsigned video_options(){return 0;} namespace hitch { double thread_cpu_ms(){return 0;} } }\n'
    (obj/'boundaries.cpp').write_text(bindings)
    gs=bound[G.parent/'gs.cpp'].decode()
    mem='#include "gs/gs.hpp"\n#include <algorithm>\n#include <cstring>\nnamespace ps2::gs {\n'
    mem+='alignas(64) std::uint8_t g_memory[kMemorySize];\nstd::uint32_t g_setup_generation=0;\n'
    mem+=gs[gs.index('std::uint32_t g_off32['):gs.index('void raise(std::uint32_t bit)')]
    for sig in ('std::uint32_t bits_per_pixel(','void swizzle_tables(','std::uint32_t address32(','void mip_levels('):
        mem+=function(gs,sig)
    (obj/'memory.cpp').write_text(mem+'}\n')
    ipu=bound[R/'src/ipu/ipu.cpp'].decode()
    (obj/'fmv_ipu_csc.inc').write_text('namespace ps2::ipu {\nint g_th0=0,g_th1=0;\n'
        'template <bool Rgb16>\n'+function(ipu,'void convert_block(')+'}\n')
    shader_text={name:bound[G/name].decode() for _,name in shaders}
    (obj/'shaders.cpp').write_text('\n'.join(f'extern const char {sym}[]=R"FMV({shader_text[name]})FMV";' for sym,name in shaders))
    sources=[local(own_sources[0]),obj/'boundaries.cpp',obj/'memory.cpp',obj/'shaders.cpp',*map(local,native_sources)]
    includes=(obj,local(R/'src'),local(R/'include'),local(ROOT/'native'),local(engine/'include'),
              G,G.parent,R/'src',R/'include',engine/'include',ROOT/'native',TEST/'vendor/wgpu-native/include')
    flags=[os.environ.get('CXX','c++'),'-std=c++20','-DPS2_GPU','-O0','-ffp-contract=off',
        '-ffunction-sections','-fdata-sections',*['-I'+str(p) for p in includes]]
    def compile_one(src):
        target=obj/(src.stem+'.o')
        subprocess.run([*flags,'-c',str(src),'-o',str(target)],check=True,timeout=150)
        return str(target)
    with ThreadPoolExecutor(max_workers=4) as pool:
        objects=list(pool.map(compile_one,sources))
    assert all(p.read_bytes()==b for p,b in bound.items()), 'renderer changed while compiling fixture'
    exe=obj/'fmv-wgpu'
    lib=args.wgpu_library
    subprocess.run([flags[0],*objects,str(lib),'-pthread','-Wl,--gc-sections','-Wl,-rpath,'+str(lib.parent),'-o',str(exe)],
                   check=True,timeout=75)
    return exe,{str(p.relative_to(ROOT)): retail.sha(b) for p,b in bound.items()}


def ipu_rgb(planes, iw, ih):
    # Independent oracle in planar coordinates; no decoder-object, strip
    # unpacking or raster interpolation shared with the Vulkan render.
    luma = 149*np.maximum(planes[0].astype(np.int32).reshape(ih,iw)-16,0)
    cb,cr = (p.astype(np.int32).reshape(ih//2,iw//2).repeat(2,0).repeat(2,1)-128 for p in planes[1:])
    rgb = np.stack((luma+204*cr,luma-50*cb-104*cr,luma+258*cb),axis=2)
    return np.clip((rgb+64)>>7,0,255).astype(np.uint8)


def verify_native(work, decoded):
    """Check the selected physical lattice before the final 4:3 blit."""
    vw, vh = 1022, OH

    def resolve_axis(a, extent, axis):
        a = np.moveaxis(a, axis, 0)
        n = a.shape[0]
        lo = np.arange(extent)*n
        hi = lo+n
        # Integer area overlaps, independent of the shader's per-pixel loop.
        cell = lo//extent
        total = np.zeros((extent, *a.shape[1:]), dtype=np.float64)
        for shift in range((n+extent-1)//extent+1):
            start = cell+shift
            weight = np.maximum(0, np.minimum(hi, (start+1)*extent)-np.maximum(lo,start*extent))
            total += a[np.minimum(start,n-1)] * (weight/n).reshape(extent,1,1)
        return np.moveaxis(total, 0, axis)

    cases = [('native-100', 100, False, False), ('native-125', 125, False, False)]
    if decoded.shape[1] == W:
        cases.append(('native-linear-125', 125, True, False))
    cases += [(f'movie-bank-{name}', 125, False, modified) for name, modified in (
        ('a', False), ('hold-a', False), ('b', True), ('hold-b', True), ('after-b-write', False))]
    other_bank = decoded.copy()
    other_bank[0,0] = [0x73,0x0f,0xdb]
    ih, iw, _ = decoded.shape
    results = {}
    for name, percent, linear, modified in cases:
        tw, th = ((n*percent+99)//100 for n in (vw,vh))
        target = np.fromfile(work/(name+'.rgba'),np.uint8).reshape(th,(tw+63)&~63,4)[:,:tw]
        if linear:
            x = np.clip((np.arange(tw)+0.5)*iw/tw-0.5,0,iw-1)
            y = np.clip((np.arange(th)+0.5)*ih/th-0.5,0,ih-1)
            x0, y0 = x.astype(int), y.astype(int)
            a = decoded[:,x0]*(1-(x-x0))[None,:,None]+decoded[:,np.minimum(x0+1,iw-1)]*(x-x0)[None,:,None]
            expected = np.rint(a[y0]*(1-(y-y0))[:,None,None]+a[np.minimum(y0+1,ih-1)]*(y-y0)[:,None,None])
        else:
            x = (2*np.arange(tw)+1)*iw//(2*tw)
            y = (2*np.arange(th)+1)*ih//(2*th)
            expected = (other_bank if modified else decoded)[y[:,None],x]
        delta = int(np.abs(target[:,:,:3].astype(np.int16)-expected.astype(np.int16)).max())
        assert delta <= int(linear) and np.all(target[:,:,3]==255), (name,delta)
        canvas = np.fromfile(work/(name+'-blit.rgba'),np.uint8).reshape(OH,(OW+63)&~63,4)[:,:OW]
        assert np.all(canvas[:,:,3]==255) and not np.any(canvas[:,:171,:3]) and not np.any(canvas[:,1193:,:3])
        visible = canvas[:,171:1193,:3]
        resolved = target[:,:,:3] if percent==100 else np.rint(resolve_axis(resolve_axis(target[:,:,:3],vw,1),vh,0))
        blit_delta = int(np.abs(visible.astype(np.int16)-resolved.astype(np.int16)).max())
        assert blit_delta <= (percent!=100), (name,blit_delta)
        results[name] = {'target':[tw,th], 'target_max_rgb_error':delta, '4x3_resolve_max_rgb_error':blit_delta}
    return results


def verify(work, out, proof, planes, scale=1):
    from PIL import Image, ImageDraw

    scan_w, scan_h = W*scale, H*scale
    def read(name, blit=False):
        if blit:
            return np.fromfile(work/(name+'-blit.rgba'),np.uint8).reshape(OH,(OW+63)&~63,4)[:,:OW]
        return np.fromfile(work/(name+'.rgba'),np.uint8).reshape(scan_h,scan_w,4)
    results={}
    roll = proof['decoded_size'] == [320, 224]
    for kind in (('point',) if roll else ('point','blend')):
        old=read(kind+'-legacy')
        new=read(kind+'-whole')
        assert np.array_equal(new,read(kind+'-repeat'))
        old_blit=read(kind+'-legacy',True)
        new_blit=read(kind+'-whole',True)
        assert np.array_equal(new_blit,read(kind+'-repeat',True))
        assert not np.any(new_blit[:,:171,:3]) and not np.any(new_blit[:,1193:,:3])
        assert np.all(new_blit[:,:,3] == 255)
        band=np.zeros(scan_w,dtype=bool)
        step=proof['strip_dst_width']*scale
        for x in range(step,scan_w,step):
            band[x-scale:x+scale]=True
        delta=np.abs(old[:,:,:3].astype(np.int16)-new[:,:,:3].astype(np.int16)).max(axis=2)
        assert np.std(new[:,:,:3])>15, 'missing retail image'
        measured={'diff_pixels':int(np.count_nonzero(delta)), 'max_rgb_delta':int(delta.max()),
                  'strip_boundary_diff_pixels':int(np.count_nonzero(delta[:,band])),
                  'diff_rgba_pixels':int(np.count_nonzero(np.any(old!=new,axis=2))),
                  'blit_diff_rgba_pixels':int(np.count_nonzero(np.any(old_blit!=new_blit,axis=2)))}
        if roll:
            samples_per_texel = 2*scale
            expected=ipu_rgb(planes,*proof['decoded_size']).repeat(samples_per_texel,0).repeat(samples_per_texel,1)
            for label,pixels in (('legacy',old),('whole',new)):
                measured[label+'_point_2x_oracle_diff_pixels']=int(np.count_nonzero(np.any(pixels[:,:,:3]!=expected,axis=2)))
        else:
            assert np.max(delta[:,1:-1][:,~band[1:-1]]) <= 1, (kind, measured)
            assert np.max(delta) <= 2, (kind, measured)
            if kind == 'blend':
                assert np.all(new[341*scale:349*scale,147*scale:166*scale,:3] == [37,130,240])
            else:
                assert not np.all(new[341*scale:349*scale,147*scale:166*scale,:3] == [37,130,240]), 'clean retail crop includes the test overlay'
        results[kind]=measured
    before,after=(read('point-'+kind,not roll) for kind in ('legacy','whole'))
    # Same unscaled physical crop; for the 2× case show the GS pixels before final blit.
    coords=(0,240,464,432) if roll else (650,283,1055,689)
    if scale==3:
        coords=(640,680,1104,872)
    title=Path(proof['movie']).stem.upper()
    panels=[Image.fromarray(p[:,:,:3]).crop(coords) for p in (before,after)]
    w,h=panels[0].size
    sheet=Image.new('RGB',(w,2*(h+22)),(25,25,25)); draw=ImageDraw.Draw(sheet)
    for i,(panel,label) in enumerate(zip(panels,(f'Retail {title} — original strip replay',f'Retail {title} — single whole image'))):
        y=i*(h+22); sheet.paste(panel,(0,y+22)); draw.text((5,y+4),label,fill=(235,235,235))
    sheet.save(out/f'{title.lower()}-compare.png')
    if not roll:
        Image.fromarray(after[:,:,:3]).save(out/f'{title.lower()}-4x3.png')
    native = verify_native(work, ipu_rgb(planes,*proof['decoded_size']))
    return {'scanout': [W*scale,H*scale], 'offscreen_surface': [OW,OH], 'viewport': [171,0,1022,767], 'native_scanout':native,
            'crop_space': 'scanout' if roll else 'offscreen_surface', 'crop_ltrb': coords, 'cases': results}


def main():
    p=ArgumentParser(description=__doc__)
    for k in ('elf','sfd','unit','work-dir','out-dir','wgpu-library'):
        p.add_argument('--'+k,type=lambda x: Path(x).resolve(),required=True)
    p.add_argument('--record',type=int,choices=MOVIES,default=94)
    p.add_argument('--frame',type=int,help='zero-based decoded index; defaults to a nonblank frame selected for each movie')
    p.add_argument('--internal-scale',type=int,choices=(1,3),default=1)
    args=p.parse_args()
    if args.internal_scale==3 and MOVIES[args.record][1]!=320:
        p.error('3x scanout oracle is currently for a 320×224 point-sampled source')
    if args.frame is None:
        args.frame=MOVIES[args.record][3]
    if args.frame < 0:
        p.error('--frame must be nonnegative')
    args.work_dir.mkdir(parents=True,exist_ok=True)
    args.out_dir.mkdir(parents=True,exist_ok=True)
    proof,planes=fixture(args)
    exe,binding=build(args)
    env={k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env.update(PS2_GPU_BACKEND='vulkan', PS2_GPU_FALLBACK='1', PS2_GPU_SUBMIT_THREAD='0', PS2_TILE_THREAD='0')
    command=[str(exe),str(args.work_dir)]
    if args.internal_scale!=1:
        command.append(str(args.internal_scale))
    run=subprocess.run(command,env=env,capture_output=True,text=True,timeout=180)
    print(run.stdout+run.stderr,flush=True)
    assert run.returncode == 0 and 'PASS certified native FMV' in run.stdout and 'PASS FMV' in run.stdout and 'Validation Error' not in run.stderr
    device=next(line for line in run.stderr.splitlines() if line.startswith('[gpu]') and ' on Vulkan' in line)
    comparison=verify(args.work_dir,args.out_dir,proof,planes,args.internal_scale)
    point=comparison['cases']['point']
    passed=not any(point.values())
    if args.internal_scale==3 and proof['decoded_size']==[320,224]:
        # At a dense grid the original strip implementation may hit padding.
        # Accept only the independent continuous-source oracle, not old-path pixels.
        passed=point['whole_point_2x_oracle_diff_pixels']==0
    gpu_path=G/'gpu.cpp'
    report={'status':'PASS' if passed else 'FAIL', 'source':proof,'source_binding':binding, 'device':device,
            'fixture_grid_override':args.internal_scale if args.internal_scale!=1 else None,
            'compiled_gpu_cpp_sha256':retail.sha((args.work_dir/'bound'/gpu_path.relative_to(ROOT)).read_bytes()),
            'observer':run.stdout.strip().splitlines(), **comparison}
    (args.out_dir/'report.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report['cases']))
    if not passed:
        p.exit(1,f"{proof['movie']}: point pixel parity failed; see report.json and comparison crop\n")


if __name__=='__main__':
    main()
