"""Real TIM assets through production CPU GS; explicit test-only sampler state."""
import hashlib
import os
from pathlib import Path
import subprocess
import pytest
from test_native_animation_timing import ROOT, PakReader, root_files, ar, asset_registry, resource_profile


def test_real_tim1_cpu_gs(tmp_path):
    inputs=[os.environ.get(k) for k in ('AT1_ELF','AT1_SYSTEM_MENU_GENERATED','AT1_ANIMATION_PAK')]
    if not all(inputs):pytest.skip('requires private pinned ELF, original AOT and disc.at1pak')
    elf,generated,pak_path=map(Path,inputs);data=elf.read_bytes();profile=resource_profile.load_profile();resource_profile.validate_elf(data,profile)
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

    runtime=ROOT/'upstream/runtime/runtime'
    source=(runtime/'src/gs/gif.cpp').read_text()
    begin=source.index('struct Path {')
    end=source.index('// In the path argument',begin)
    (tmp_path/'gif_walk.inc').write_text(source[begin:end])
    exe=tmp_path/'tim1-gs'
    subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-g',
        '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
        '-ffunction-sections','-fdata-sections','-I'+str(tmp_path),
        '-I'+str(ROOT/'native'),'-I'+str(runtime/'include'),'-I'+str(runtime/'src'),
        str(ROOT/'tests/tim1_gs_cpu.cpp'),str(ROOT/'tests/tim1_gs_boundaries.cpp'),
        str(runtime/'src/gs/gs.cpp'),str(runtime/'src/gs/raster.cpp'),
        '-Wl,--gc-sections','-o',str(exe)],check=True)
    env={k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env.update(ASAN_OPTIONS='detect_leaks=0',PS2_GS='cpu',PS2_SCALE='1')
    for path in paths:subprocess.run([str(exe),str(path)],check=True,env=env)
