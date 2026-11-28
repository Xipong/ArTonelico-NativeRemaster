"""Offscreen kind=0 midpoint of two original packets; controlled GS/VRAM, not live.

Run with AT1_HSE_OFFSCREEN=1 and HSE_WITNESS_ZIP (the pinned private receipt
used by test_battle_hse_raster and listed in docs/rendering/scene/native-scene-capture.md):
    python -m pytest -q -s tests/rendering/effects/test_battle_hse_midpoint.py
No guest execution, window, or user assets.
"""
import os
from pathlib import Path
import struct
import subprocess

import pytest
from rendering.effects.test_battle_hse_gif import HERE, ROOT, RT, source
from rendering.effects.test_battle_hse_raster import retained_rows
from test_gpu_present_ack import scope


WIDTH, HEIGHT = 640, 448
OFX, OFY = 24000, 32000
BACKDROP = (20, 32, 45, 55)


def build(work):
    sdk = Path(os.environ.get('AT1_WGPU_SDK', ROOT.parents[1] /
               'toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))
    lib = sdk/'lib/libwgpu_native.so'
    if not lib.is_file() or not (sdk/'include/webgpu/wgpu.h').is_file():
        pytest.skip('requires installed Linux AT1_WGPU_SDK')
    gpu = RT/'src/gs/gpu'
    gs = (RT/'src/gs/gs.cpp').read_text()
    transport = source().split('#include "gpu/setup.hpp"', 1)[0]
    assert transport.count('void texflush(){}') == transport.count('void load_clut(std::uint64_t){}') == 1
    recorder = scope(transport, 'void draw(State &s,const Vertex *vertices,int needed) {')
    transport = transport.replace(recorder, 'void draw(const State &,const Vertex *,int);')
    transport = transport.replace('void texflush(){}', 'void texflush();')
    transport = transport.replace('void load_clut(std::uint64_t){}', 'void load_clut(std::uint64_t);')
    clut = scope(gs, 'void load_clut(std::uint64_t tex0) {')
    begin = gs.index('std::uint32_t g_off32[')
    memory = gs[begin:gs.index('void raise(std::uint32_t bit)', begin)]
    transport += '\nnamespace ps2::gs {\nalignas(64) std::uint8_t g_memory[kMemorySize];\n'
    transport += 'namespace gpu {void load_clut(std::uint64_t,std::uint64_t);}\n'
    transport += memory + '\n' + '\n'.join(scope(gs, sig) for sig in (
        'std::uint32_t bits_per_pixel(', 'void swizzle_tables(', 'std::uint32_t address32(', 'void mip_levels('))
    transport += '\nnamespace trace {constexpr unsigned g_frame=0,g_number=0;bool traced(unsigned){return false;}}\n'
    transport += clut + '\n}\n#define AT1_HSE_MIDPOINT_TRANSPORT\n#include "battle_hse_midpoint_gpu.inc"\n'
    (work/'transport.cpp').write_text(transport)
    renderer = f'#include "{gpu / "gpu.cpp"}"\n#include "battle_hse_midpoint_gpu.inc"\n'
    for symbol, name in [('kGsShader','gs.wgsl'), ('kBlitShader','blit.wgsl'),
                         ('kWindowUiShader','window_ui.wgsl'), ('kHwShader','hwdraw.wgsl')]:
        text = (gpu/name).read_text()
        assert ')HSE_SHADER"' not in text
        renderer += f'extern const char {symbol}[]=R"HSE_SHADER({text})HSE_SHADER";\n'
    (work/'renderer.cpp').write_text(renderer)
    exe = work/'fixture'
    subprocess.run(['g++', '-std=c++20', '-DPS2_GPU', '-O0', '-g0', '-mavx2', '-no-pie', '-pthread',
                    '-ffunction-sections', '-fdata-sections', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-Wl,--gc-sections', '-Wl,-rpath,'+str(lib.parent),
                    *['-I'+str(p) for p in (HERE, ROOT/'native', RT/'include', RT/'src', RT/'src/gs', sdk/'include')],
                    *map(str, [work/'transport.cpp', work/'renderer.cpp', *[gpu/(n+'.cpp') for n in
                              ('tiles','hwdraw','hwstat','at1_hd_textures')], lib]), '-o', str(exe)], check=True, timeout=180)
    return exe


def vertices(packet):
    assert len(packet) == 176 and struct.unpack_from('<QQ', packet) == (0xa0aa400000008001, 0xffffff5353535316)
    assert struct.unpack_from('<Q8x4I', packet, 16) == (0x20158a4621313540, 128, 128, 128, 128)
    result = []
    for i in range(4):
        u, v = struct.unpack_from('<II', packet, 48+32*i)
        x, y, z, control = struct.unpack_from('<IIII', packet, 64+32*i)
        assert u < 0x4000 and v < 0x4000 and x < 0x10000 and y < 0x10000 and not control & 0x8000
        result.append((x, y, z, u, v))
    return result


def source_midpoint(left, right):
    """Independent four-descriptor midpoint on the unmodified PACKED layout."""
    mid = bytearray(left)
    for i, (a, b) in enumerate(zip(vertices(left), vertices(right), strict=True)):
        assert a[3:] == b[3:]  # correspondence is not inferred from screen position
        for j in range(3):
            struct.pack_into('<I', mid, 64+32*i+4*j, (a[j]+b[j])//2)
    return mid


def orient(a, b, c):
    return (b[0]-a[0])*(c[1]-a[1]) - (b[1]-a[1])*(c[0]-a[0])


def source_raster(packet):
    """Integer edge coverage, affine UV and GS blend, with no compiled inputs.

    Scale 1; point-sampled PSMT8/TEXA/CSM1 textured strip, flat RGBA=0x80808080.
    Work in source 1/16-pixel units and use ordinary integer top-left rules.
    """
    corners = vertices(packet)
    image = bytearray(bytes(BACKDROP)*(WIDTH*HEIGHT))
    painted = 0
    for strip in (corners[:3], corners[1:]):
        a, b, c = strip
        area = orient(a, b, c)
        assert area
        if area < 0:
            b, c, area = c, b, -area
        edges = ((b, c), (c, a), (a, b))
        top_left = [end[1] < start[1] or (end[1] == start[1] and end[0] > start[0]) for start, end in edges]
        for y in range((min(p[1] for p in strip)-OFY+15)//16, (max(p[1] for p in strip)-OFY+15)//16):
            for x in range((min(p[0] for p in strip)-OFX+15)//16, (max(p[0] for p in strip)-OFX+15)//16):
                pt = (x*16+OFX, y*16+OFY)
                weights = [orient(start, end, pt) for start, end in edges]
                if any(w < 0 or (not w and not inc) for w, inc in zip(weights, top_left)):
                    continue
                u, v = [(sum(w*p[k] for w, p in zip(weights, (a,b,c)))//(16*area))%256 for k in (3,4)]
                index = (u//5+3*(v//7))%251
                color = [(5+index%26)*8, (3+(3*index)%28)*8, (7+(7*index)%23)*8]
                at = (y*WIDTH+x)*4
                assert tuple(image[at:at+4]) == BACKDROP  # no overlapping strip samples
                image[at:at+4] = bytes([(s+d)//2 for s,d in zip(color,BACKDROP[:3])] + [64])
                painted += 1
    return bytes(image), painted


def rows_for_pair(rows):
    # The two consecutive observations are the same part of cel 10 with
    # identical material/UV. The cel-11 row is not a compatible endpoint.
    left, right = rows[1:]
    assert right['source_frame'] == left['source_frame'] + 1
    for key in ('scratch_epoch','battle','actor','actor_id','side','resource','cel','ordinal','part_count','part','writer_pc'):
        assert left[key] == right[key], key
    return left, right


@pytest.mark.skipif(os.environ.get('AT1_HSE_OFFSCREEN') != '1', reason='explicit offscreen WebGPU opt-in')
def test_battle_hse_kind0_midpoint(retained_rows, tmp_path):
    left, right = rows_for_pair(retained_rows)
    a, b = (bytes.fromhex(row['packet']) for row in (left,right))
    mid = source_midpoint(a,b)
    expected = [source_raster(packet) for packet in (a,b,mid)]
    packet_file, output = tmp_path/'source.bin', tmp_path/'readback.rgba'
    with packet_file.open('wb') as stream:
        for row, packet in [(left,a),(right,b),(left,mid)]:
            dma = row['dma']
            stream.write(struct.pack('<4I', row['source_frame'], dma['address'], dma['qwc'], dma['offset'])+packet)
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env.update(PS2_GPU_REPLAY_VERIFY='2', PS2_GPU_SUBMIT_THREAD='0', PS2_TILE_THREAD='0', PS2_SCALE='1', PS2_TILE='16',
               PS2_DECODE='0', PS2_DECODE_CACHE='0', ASAN_OPTIONS='detect_leaks=0:halt_on_error=1',
               UBSAN_OPTIONS='print_stacktrace=1')
    proc = subprocess.run([str(build(tmp_path)), str(packet_file), str(output)], env=env,
                          capture_output=True, text=True, timeout=90)
    assert proc.returncode == 0, proc.stdout+proc.stderr
    assert 'Validation Error' not in proc.stderr
    print(proc.stderr, proc.stdout, sep='')
    rendered = output.read_bytes()
    size = WIDTH*HEIGHT*4
    assert len(rendered) == 5*size
    ga, gb, gm_source, gm, stale = [rendered[i:i+size] for i in range(0,len(rendered),size)]
    for label, got, (want, covered) in zip(('left','right','raw middle','isolated middle'), (ga,gb,gm_source,gm),
                                          [*expected,expected[2]], strict=True):
        mismatches = [p//4 for p in range(0,size,4) if got[p:p+4] != want[p:p+4]]
        assert not mismatches, (label,len(mismatches),[(p%WIDTH,p//WIDTH,tuple(got[p*4:p*4+4]),
                                                        tuple(want[p*4:p*4+4])) for p in mismatches[:8]])
        assert covered > 1000
    stale_rgb_errors = sum(stale[i:i+3] != gm[i:i+3] for i in range(0,size,4))
    assert stale_rgb_errors > 0
    # Negative control for frame/pixel interpolation: at least one midpoint
    # RGB is neither endpoint nor their (floor/ceil) componentwise average.
    assert any(gm[i:i+3] not in (ga[i:i+3],gb[i:i+3]) and
               any(abs(2*gm[i+c]-ga[i+c]-gb[i+c]) > 1 for c in range(3)) for i in range(0,size,4))
    print(f'Full RGBA oracle: {WIDTH}x{HEIGHT}, covered {[n for _,n in expected]}; '
          f'stale-bin RGB mismatches: {stale_rgb_errors}')
