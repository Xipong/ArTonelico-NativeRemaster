#!/usr/bin/env python3
"""Run a private production-WGPU witness on offscreen Linux Vulkan."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys

from run_pc_scene_wgpu import G, R, ROOT, painter_sources

sys.path.insert(0,str(ROOT/'tools'))
from instrument_direct_material import GPU, patch_gpu
from read_direct_material import read, linear_lanes

EFF2_SHA256 = '56572a29b6119f5e293f259b9a07ce52937b103b945dc8c9fd189bf83accad56'


def extract_eff2(data, dst):
    from artonelico_resources import decompress_lzr, read_elf_index
    from asset_registry import fp_tables
    from resource_profile import load_profile, validate_elf

    elf = (data/'boot.elf').read_bytes()
    profile = load_profile()
    image = validate_elf(elf,profile)
    ident,_,name = struct.unpack('<III',image.read(0x4373ac,12))
    assert ident==232 and image.cstring(name,64)==b'res/TIM/effect/eff_2.tm2\0'
    rpk = data/'assets/RPK.BIN'
    roots = read_elf_index(elf,rpk.stat().st_size)
    (row,) = [x for x in fp_tables(elf,roots,profile) if x[1].name=='fpack/effect.fp']
    ordinal,pack,_,_,members = row
    member = members[17]
    assert ordinal==2490 and member.name=='res/TIM/effect/eff_2.tm2.lzr'
    with rpk.open('rb') as file:
        file.seek(pack.offset+member.offset)
        tim = decompress_lzr(file.read(member.size),maximum_size=0x4440)
    assert len(tim)==0x4440 and hashlib.sha256(tim).hexdigest()==EFF2_SHA256
    dst.write_bytes(tim)
    return tim


def decoded_cases(run, data, out):
    src = out/'eff_2.tm2'
    tim = extract_eff2(data,src)
    def execute(**opts):
        return run(src,PS2_DECODE='1',PS2_DECODE_CACHE='1',**opts)
    baseline = execute()
    roster = re.findall(r'^(fresh|kept) (\d+:\d+:\d+:3780) command=(\d+) offset=(\d+)$',baseline.stdout,re.M)
    assert [row[0] for row in roster]==['fresh','kept'] and roster[0][3]==roster[1][3]

    def compare(path, code):
        result = subprocess.run([sys.executable,ROOT/'tools/read_direct_material.py',path,'--tim2',src,
                                 '--sha256',EFF2_SHA256],capture_output=True,text=True,timeout=15)
        assert result.returncode==code, result.stdout+result.stderr
        report = json.loads(result.stdout)
        assert report['schema']=='at1-decoded-material-v2' and report['asset_sha256']==EFF2_SHA256
        return report['readers'][0]

    reports = {}
    for (kind,pick,command,offset),worker in zip(roster,('0','1'),strict=True):
        dst = out/f'{kind}-decoded.bin'
        result = execute(AT1_DECODED_MATERIAL=pick,AT1_DIRECT_MATERIAL_FILE=str(dst),PS2_GPU_SUBMIT_THREAD=worker)
        submission = read(dst)
        sample, = submission.samples
        assert submission.version==2 and (submission.serial,sample.setup,sample.slot)==tuple(map(int,pick.split(':')[:3]))
        assert sample.command==int(command) and sample.sampler[24]==int(offset) and sample.scale==2
        assert not sample.packed and len(sample.decoded_rgba)==128*128*4 and sample.clut!=struct.pack('<I',0xf00dce11)*256
        assert result.stderr.count('status=mapped')==1 and f'submit_worker={worker}' in result.stdout
        row = compare(dst,0)
        assert row['decoded_pixels']==16384 and row['decoded_pixels_mismatch']==row['current_latch_entries_mismatch']==0
        reports[kind] = row
    assert reports['fresh']['decoded_rgba_sha256']==reports['kept']['decoded_rgba_sha256']

    cached = out/'kept-decoded.bin'
    source = out/'source-decoded.bin'
    result = execute(AT1_DECODED_MATERIAL='source:45:3780',AT1_RENDER_TAIL_TRACE='44:45',
                     AT1_DIRECT_MATERIAL_FILE=str(source))
    anchored = read(source)
    assert anchored.source==anchored.marker==45 and anchored.serial==read(cached).serial
    assert anchored.samples==read(cached).samples and result.stderr.count('status=mapped')==1
    misbound = out/'source-not-selected.bin'
    result = execute(AT1_DECODED_MATERIAL='source:46:3780',AT1_RENDER_TAIL_TRACE='44:46',
                     AT1_DIRECT_MATERIAL_FILE=str(misbound))
    assert not misbound.exists() and 'status=mapped' not in result.stderr

    different_latch = bytearray(cached.read_bytes())
    different_latch[48+192+128*128*4+3] ^= 1
    latch_only = out/'different-latch.bin'
    latch_only.write_bytes(different_latch)
    row = compare(latch_only,0)
    assert row['decoded_pixels_mismatch']==0 and row['current_latch_entries_mismatch']==1

    mismatch = out/'decoded-mismatch.bin'
    execute(AT1_DECODED_MATERIAL=roster[1][1],AT1_DIRECT_MATERIAL_FILE=str(mismatch),AT1_TEST_MUTATE_RGBA='1')
    row = compare(mismatch,1)
    indices = tim[0x40:0x4040]
    assert row['decoded_pixels_mismatch']==indices.count(indices[77*128+19]) and row['current_latch_entries_mismatch']==1

    refused = out/'decoded-refused.bin'
    result = execute(AT1_DECODED_MATERIAL=roster[1][1],AT1_DIRECT_MATERIAL_FILE=str(refused),AT1_TEST_INVALID_OFFSET='1')
    assert 'status=decoded-range-invalid' in result.stderr and 'status=mapped' not in result.stderr
    try:
        read(refused)
    except ValueError as error:
        assert 'no complete roster' in str(error)
    else:
        raise AssertionError('out-of-bounds decoded image admitted')
    print('PASS ordered decoded eff_2: 16,384 actual RGBA words in fresh and kept readers; mismatch and invalid interval refused')
    return {'asset_sha256':EFF2_SHA256,'readers':reports,'refused_invalid_range':True,
            'gpu_mutated_pixels':row['decoded_pixels_mismatch'],'separate_current_latch':True}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--eff2-data',type=Path,help='installed retail component root; adds decoded-cache witness')
    args = parser.parse_args()
    obj = Path(os.environ['AGENT_OBJ_DIR'])
    out = Path(os.environ['AGENT_OUT_DIR'])
    sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT',
               '/home/xipong/agent-work-main/toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))
    lib = (sdk/'lib/libwgpu_native.so').resolve(strict=True)
    engine = ROOT/'upstream/runtime/engine'
    staged = obj/'gs/gpu/gpu.cpp'
    staged.parent.mkdir(parents=True)
    staged.write_text(patch_gpu((ROOT/GPU).read_text(encoding='utf-8')),encoding='utf-8')
    sources = [ROOT/'tests/direct_material_wgpu.cpp', *painter_sources(obj)[1:], G/'authored_painter.cpp',
               *(engine/name for name in ('wgpu_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp','wgpu_effect.cpp', 'scene_renderer.cpp','hse_geometry.cpp'))]
    cxx = os.environ.get('CXX','clang++')
    flags = ['-std=c++20','-O1','-ffp-contract=off','-DPS2_GPU','-ffunction-sections','-fdata-sections','-pthread',
             *['-I'+str(p) for p in (obj,G,R/'src',R/'include',ROOT/'native',engine/'include',sdk/'include')]]
    def compile_one(src):
        dst = obj/(src.stem+'.o')
        subprocess.run([cxx,*flags,'-c',src,'-o',dst],check=True,timeout=180)
        return dst
    with ThreadPoolExecutor(3) as pool:
        objects = list(pool.map(compile_one,sources))
    binary = obj/'direct-material'
    subprocess.run([cxx,*objects,'-Wl,--gc-sections','-pthread',lib,'-Wl,-rpath,'+str(lib.parent),'-o',binary],
                   check=True,timeout=120)
    env = {k:v for k,v in os.environ.items() if not k.startswith(('PS2_','AT1_'))}
    env.update(XDG_RUNTIME_DIR=str(obj),XDG_CACHE_HOME=str(obj/'cache'),PS2_GPU_BACKEND='vulkan',PS2_GPU_FALLBACK='1',
               PS2_TILE_THREAD='0',PS2_GPU_SUBMIT_THREAD='0',PS2_DECODE_CACHE='0',PS2_DECODE='0',PS2_SCALE='2')
    def run(*args, **overrides):
        result = subprocess.run([binary,*args],env={**env,**overrides},capture_output=True,text=True,timeout=130)
        assert result.returncode==0 and 'original raster pixels' in result.stdout and 'Validation Error' not in result.stderr, result.stdout+result.stderr
        print(result.stdout + '\n'.join(line for line in result.stderr.splitlines()
                                        if line.startswith('[direct-material]')),flush=True)
        return result
    baseline = run()
    roster = re.findall(r'^reader (\d+:\d+:\d+:37c0) command=(\d+)$',baseline.stdout,re.M)
    assert len(roster)==2 and roster[0][0]!=roster[1][0]

    evidence = {}
    for thread in ('0','1'):
        dst = out/f'ordered-{thread}.bin'
        result = run(AT1_DIRECT_MATERIAL=','.join(pick for pick,_ in roster), AT1_DIRECT_MATERIAL_FILE=str(dst),
                     PS2_GPU_SUBMIT_THREAD=thread)
        submission = read(dst)
        assert submission.source==0 and submission.marker==submission.ee==0
        assert len(submission.samples)==2 and len({p.slot for p in submission.samples})==1
        for phase,sample in enumerate(submission.samples):
            pick,command = roster[phase]
            assert (submission.serial,sample.setup,sample.slot)==tuple(map(int,pick.split(':')[:3]))
            assert sample.command==int(command) and sample.scale==2
            expected = bytes((x*73+y*129+phase*37+19)&255 for y in range(128) for x in range(128))
            assert linear_lanes(sample)==(expected,)*4
            expected_clut = [(i<<24)|((0x31+phase)<<16)|((i^0xb3)<<8)|(phase*73+3) for i in range(256)]
            assert all(int.from_bytes(sample.clut[i*4:i*4+4],'little')==p for i,p in enumerate(expected_clut))
        assert f'submit_worker={thread}' in result.stdout
        assert result.stderr.count('status=mapped')==2
        evidence[thread] = hashlib.sha256(dst.read_bytes()).hexdigest()
    assert len(set(evidence.values()))==1
    # Exercise the actual CLI's CSM1 source projection against the one-reader
    # fixture, then independently mutate one raw alpha lane in its source.
    src = out/'fixture.tm2'
    palette = tuple((i<<24)|(0x31<<16)|((i^0xb3)<<8)|3 for i in range(256))
    indices = bytes((x*73+y*129+19)&255 for y in range(128) for x in range(128))
    header = bytearray(64)
    header[:8] = b'TIM2\3\0\1\0'
    struct.pack_into('<IIIHH4BHHQQ',header,16,48+16384+1024,1024,16384,48,256,0,1,3,5,128,128,
                     0x20059285dd30b7c0,0x260)
    raw_palette = b''.join(struct.pack('<I',palette[(i&~24)|((i&8)<<1)|((i&16)>>1)]) for i in range(256))
    src.write_bytes(header+indices+raw_palette)
    one = out/'one.bin'
    run(AT1_DIRECT_MATERIAL=roster[0][0],AT1_DIRECT_MATERIAL_FILE=str(one))
    def compare(code):
        result = subprocess.run([sys.executable,ROOT/'tools/read_direct_material.py',one,'--tim2',src,'--sha256',
                                 hashlib.sha256(src.read_bytes()).hexdigest()],capture_output=True,text=True,timeout=15)
        assert result.returncode==code, result.stderr
        return json.loads(result.stdout)['readers'][0]
    assert compare(0)['clut_entries_mismatch']==0
    changed = bytearray(src.read_bytes()); changed[-1]^=128; src.write_bytes(changed)
    mismatch = compare(1)
    assert mismatch['clut_entries_mismatch']==1 and not any(mismatch['indices_mismatch'])
    selected = roster[0][0].split(':')
    wrong = ':'.join([*selected[:2],str(int(selected[2])+1),selected[3]])
    refused = out/'refused.bin'
    assert 'status=sampler-mismatch' in run(AT1_DIRECT_MATERIAL=wrong,AT1_DIRECT_MATERIAL_FILE=str(refused)).stderr
    try:
        read(refused)
    except ValueError:
        pass
    else:
        raise AssertionError('empty/refused trace admitted')
    result = {'schema':'at1-offscreen-direct-material-v1','roster':roster,'sync_worker_binary_sha256':evidence,
              'gpu_source_sha256':hashlib.sha256(staged.read_bytes()).hexdigest(),'refused_wrong_slot':True,
              'observation':'known synthetic texels and CLUT, two rasters, later physical overwrite of same slot and texels'}
    if args.eff2_data:
        result['decoded_eff2'] = decoded_cases(run,args.eff2_data,out)
    (out/'witness.json').write_text(json.dumps(result,indent=2)+'\n',encoding='utf-8')
    print('PASS ordered direct material: every scale² lane and 256 entries; sync and worker; wrong-slot refusal')


if __name__=='__main__':
    main()
