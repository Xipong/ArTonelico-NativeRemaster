#!/usr/bin/env python3
"""Offscreen retail ENDING20 / OP_ROLL1 GS replay (no OS surface or game launch)."""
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
from PIL import Image, ImageDraw

from gs_date24_native import function

ROOT = Path(__file__).resolve().parents[1]
R = ROOT / 'upstream/runtime/runtime'
G = R / 'src/gs/gpu'
TEST = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / 'tools'))
import inspect_movie_strip_sources as retail  # pyright: ignore[reportMissingImports]


W, H, OW, OH = 640, 448, 1365, 767
MOVIES = {
    94: ('movie/ed/ending20.sfd', W, H, 240, 'be22764f602ab8c5853027988151f151d4bb2d79751cae3c97d2ccf69c02d1b4'),
    85: ('movie/op/OP_roll1.sfd', 320, 224, 84, '6a102f2dd6ff0ae89cb846ab9d0a17734ee51607004b7e29277144c0836f2f9a'),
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
    own_sources=[TEST/'fmv_whole_frame_wgpu.cpp',R/'include/at1_fmv_frame.hpp',
                 G.parent/'at1_fmv_whole_frame.hpp',G.parent/'at1_fmv_transaction.hpp']
    native_sources=[G/(name+'.cpp') for name in ('hwdraw','hwstat','tiles','at1_hd_textures')]
    shaders=(('kHwShader','hwdraw.wgsl'),('kGsShader','gs.wgsl'),('kBlitShader','blit.wgsl'),('kWindowUiShader','window_ui.wgsl'))
    headers=[G/'gpu.hpp',G/'hwdraw.hpp',R/'include/at1_title_backdrop.hpp']
    paths=[*own_sources,*native_sources,*headers,G/'gpu.cpp',G.parent/'gs.cpp',R/'src/ipu/ipu.cpp',
           *(G/name for _,name in shaders)]
    bound={p:p.read_bytes() for p in paths}
    assert all(p.read_bytes()==b for p,b in bound.items()), 'renderer changed while taking fixture snapshot'

    def local(p):
        return shadow/p.relative_to(ROOT)

    for p,b in bound.items():
        local(p).parent.mkdir(parents=True,exist_ok=True)
        local(p).write_bytes(b)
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
    includes=(obj,local(R/'src'),local(R/'include'),G,G.parent,R/'src',R/'include',ROOT/'native',TEST/'vendor/wgpu-native/include')
    flags=[os.environ.get('CXX','c++'),'-std=c++20','-DPS2_GPU','-O0','-ffp-contract=off',
        '-ffunction-sections','-fdata-sections',*['-I'+str(p) for p in includes]]
    def compile_one(src):
        target=obj/(src.stem+'.o')
        subprocess.run([*flags,'-c',str(src),'-o',str(target)],check=True,timeout=150)
        return str(target)
    with ThreadPoolExecutor(max_workers=4) as pool:
        objects=list(pool.map(compile_one,sources))
    exe=obj/'fmv-wgpu'
    lib=args.wgpu_library
    subprocess.run([flags[0],*objects,str(lib),'-pthread','-Wl,--gc-sections','-Wl,-rpath,'+str(lib.parent),'-o',str(exe)],
                   check=True,timeout=75)
    return exe,{str(p.relative_to(ROOT)): retail.sha(b) for p,b in bound.items()}


def point_2x_rgb(planes, iw, ih):
    # Independent oracle in planar coordinates; no decoder-object, strip
    # unpacking or raster interpolation shared with the Vulkan render.
    luma = 149*np.maximum(planes[0].astype(np.int32).reshape(ih,iw)-16,0)
    cb,cr = (p.astype(np.int32).reshape(ih//2,iw//2).repeat(2,0).repeat(2,1)-128 for p in planes[1:])
    rgb = np.stack((luma+204*cr,luma-50*cb-104*cr,luma+258*cb),axis=2)
    return np.clip((rgb+64)>>7,0,255).astype(np.uint8).repeat(2,0).repeat(2,1)


def verify(work, out, proof, planes):
    def read(name, blit=False):
        if blit:
            return np.fromfile(work/(name+'-blit.rgba'),np.uint8).reshape(OH,(OW+63)&~63,4)[:,:OW]
        return np.fromfile(work/(name+'.rgba'),np.uint8).reshape(H,W,4)
    results={}
    roll = proof['record']==85
    for kind in (('point',) if roll else ('point','blend')):
        old=read(kind+'-legacy')
        new=read(kind+'-whole')
        assert np.array_equal(new,read(kind+'-repeat'))
        old_blit=read(kind+'-legacy',True)
        new_blit=read(kind+'-whole',True)
        assert np.array_equal(new_blit,read(kind+'-repeat',True))
        assert not np.any(new_blit[:,:171,:3]) and not np.any(new_blit[:,1193:,:3])
        assert np.all(new_blit[:,:,3] == 255)
        band=np.zeros(W,dtype=bool)
        for x in range(proof['strip_dst_width'],W,proof['strip_dst_width']):
            band[x-1:x+1]=True
        delta=np.abs(old[:,:,:3].astype(np.int16)-new[:,:,:3].astype(np.int16)).max(axis=2)
        assert np.std(new[:,:,:3])>15, 'missing retail image'
        measured={'diff_pixels':int(np.count_nonzero(delta)), 'max_rgb_delta':int(delta.max()),
                  'strip_boundary_diff_pixels':int(np.count_nonzero(delta[:,band])),
                  'diff_rgba_pixels':int(np.count_nonzero(np.any(old!=new,axis=2))),
                  'blit_diff_rgba_pixels':int(np.count_nonzero(np.any(old_blit!=new_blit,axis=2)))}
        if roll:
            expected=point_2x_rgb(planes,*proof['decoded_size'])
            for label,pixels in (('legacy',old),('whole',new)):
                measured[label+'_point_2x_oracle_diff_pixels']=int(np.count_nonzero(np.any(pixels[:,:,:3]!=expected,axis=2)))
        else:
            assert np.max(delta[:,1:-1][:,~band[1:-1]]) <= 1, (kind, measured)
            assert np.max(delta) <= 2, (kind, measured)
            if kind == 'blend':
                assert np.all(new[341:349,147:166,:3] == [37,130,240])
            else:
                assert not np.any(new[341:349,147:166,:3]), 'clean retail crop includes a test element'
        results[kind]=measured
    before,after=(read('point-'+kind,not roll) for kind in ('legacy','whole'))
    # Same unscaled physical crop; for the 2× case show the GS pixels before final blit.
    coords=(0,240,464,432) if roll else (650,283,1055,689)
    title='OP_ROLL1' if roll else 'ENDING20'
    panels=[Image.fromarray(p[:,:,:3]).crop(coords) for p in (before,after)]
    w,h=panels[0].size
    sheet=Image.new('RGB',(w,2*(h+22)),(25,25,25)); draw=ImageDraw.Draw(sheet)
    for i,(panel,label) in enumerate(zip(panels,(f'Retail {title} — original strip replay',f'Retail {title} — single whole image'))):
        y=i*(h+22); sheet.paste(panel,(0,y+22)); draw.text((5,y+4),label,fill=(235,235,235))
    sheet.save(out/f'{title.lower()}-compare.png')
    if not roll:
        Image.fromarray(after[:,:,:3]).save(out/'ending20-4x3.png')
    return {'scanout': [W,H], 'offscreen_surface': [OW,OH], 'viewport': [171,0,1022,767],
            'crop_space': 'scanout' if roll else 'offscreen_surface', 'crop_ltrb': coords, 'cases': results}


def main():
    p=ArgumentParser(description=__doc__)
    for k in ('elf','sfd','unit','work-dir','out-dir','wgpu-library'):
        p.add_argument('--'+k,type=lambda x: Path(x).resolve(),required=True)
    p.add_argument('--record',type=int,choices=MOVIES,default=94)
    p.add_argument('--frame',type=int,help='zero-based decoded index (default: 240 for ENDING20, 84 for OP_ROLL1)')
    args=p.parse_args()
    if args.frame is None:
        args.frame=MOVIES[args.record][3]
    if args.frame < 0:
        p.error('--frame must be nonnegative')
    args.work_dir.mkdir(parents=True,exist_ok=True)
    args.out_dir.mkdir(parents=True,exist_ok=True)
    proof,planes=fixture(args)
    exe,binding=build(args)
    env={k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env.update(PS2_GPU_BACKEND='vulkan',PS2_GPU_FALLBACK='1',PS2_GPU_SUBMIT_THREAD='0',PS2_TILE_THREAD='0',PS2_SCALE='1')
    run=subprocess.run([str(exe),str(args.work_dir)],env=env,capture_output=True,text=True,timeout=180)
    print(run.stdout+run.stderr,flush=True)
    assert run.returncode == 0 and 'PASS FMV' in run.stdout and 'Validation Error' not in run.stderr
    device=next(line for line in run.stderr.splitlines() if line.startswith('[gpu]') and ' on Vulkan' in line)
    comparison=verify(args.work_dir,args.out_dir,proof,planes)
    passed=args.record!=85 or not any(comparison['cases']['point'].values())
    report={'status':'PASS' if passed else 'FAIL', 'source':proof,'source_binding':binding, 'device':device,
            'observer':run.stdout.strip().splitlines(), **comparison}
    (args.out_dir/'report.json').write_text(json.dumps(report,indent=2)+'\n')
    print(json.dumps(report['cases']))
    if not passed:
        p.exit(1,'OP_ROLL1: Point 2x pixel parity failed; see report.json and comparison crop\n')


if __name__=='__main__':
    main()
