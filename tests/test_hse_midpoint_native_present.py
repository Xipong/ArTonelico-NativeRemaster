"""Real WebGPU C API + X11 drawable; no player, guest, desktop, or user files."""
import ctypes.util
import difflib
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
from zipfile import ZipFile
import json

import pytest
from test_battle_hse_gif import HERE, ROOT, RT, source
from test_battle_hse_midpoint import BACKDROP, HEIGHT, WIDTH, rows_for_pair, source_midpoint, source_raster
from test_battle_hse_raster import retained_rows
from test_gpu_present_ack import scope


def overlay_gpu(src):
    # The live shader layout puts CLUT at 4 and scanout scratch at 5. The old
    # sprite test's mock returned scratch for 4, concealing the real mismatch.
    assert 'g_vram,g_tables,nullptr,nullptr,g_clut,g_scratch,g_cache,g_decoded' in src
    start=src.index('struct MidpointScanout {')
    stop=src.index('// Diagnostic only: source endpoints',start)
    seam=src[start:stop]
    assert seam.count('g_replay->working(4)')==3
    assert 'kReplayScratchBinding' not in src
    return (src[:start]+'constexpr unsigned kReplayScratchBinding=5;\n\n'+
            seam.replace('g_replay->working(4)','g_replay->working(kReplayScratchBinding)')+src[stop:])


@pytest.fixture(scope='module')
def present_exe(tmp_path_factory):
    if not os.environ.get('AT1_HSE_PRESENT') == '1':
        pytest.skip('requires explicit AT1_HSE_PRESENT=1 for the private Xvfb fixture')
    sdk = Path(os.environ.get('AT1_WGPU_SDK', ROOT.parents[1] /
               'toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))
    wgpu = sdk/'lib/libwgpu_native.so'
    xlib = ctypes.util.find_library('X11')
    if not (wgpu.is_file() and xlib and shutil.which('xvfb-run') and shutil.which('xauth')):
        pytest.fail('requires installed Linux wgpu-native SDK, Xlib, Xvfb and xauth')
    assert xlib is not None
    work = tmp_path_factory.mktemp('native-hse-present')
    renderer = RT/'src/gs/gpu'
    gs = (RT/'src/gs/gs.cpp').read_text()
    transport = source().split('#include "gpu/setup.hpp"', 1)[0]
    assert transport.count('void texflush(){}') == transport.count('void load_clut(std::uint64_t){}') == 1
    recorder = scope(transport, 'void draw(State &s,const Vertex *vertices,int needed) {')
    transport = transport.replace(recorder, 'void draw(const State &,const Vertex *,int);')
    transport = transport.replace('void texflush(){}', 'void texflush();')
    transport = transport.replace('void load_clut(std::uint64_t){}', 'void load_clut(std::uint64_t);')
    start = gs.index('std::uint32_t g_off32[')
    memory = gs[start:gs.index('void raise(std::uint32_t bit)', start)]
    transport += '\nnamespace ps2::gs {\nalignas(64) std::uint8_t g_memory[kMemorySize];\n'
    transport += 'namespace gpu {void load_clut(std::uint64_t,std::uint64_t);}\n'
    transport += memory + '\n' + '\n'.join(scope(gs, sig) for sig in (
        'std::uint32_t bits_per_pixel(', 'void swizzle_tables(', 'std::uint32_t address32(', 'void mip_levels('))
    transport += '\nnamespace trace {constexpr unsigned g_frame=0,g_number=0;bool traced(unsigned){return false;}}\n'
    transport += scope(gs, 'void load_clut(std::uint64_t tex0) {') + '\n}\n'
    transport += '#define AT1_HSE_MIDPOINT_TRANSPORT\n#include "battle_hse_midpoint_gpu.inc"\n'
    (work/'transport.cpp').write_text(transport)
    # Use the established fixture's transport declarations, seed and readback,
    # not its separate midpoint implementation or offscreen `run` body.
    fixture = (HERE/'battle_hse_midpoint_gpu.inc').read_text()
    split = '#ifdef AT1_HSE_MIDPOINT_TRANSPORT\n'
    base, extra = fixture.split(split,1)
    renderer_fixture = extra.split('\n#else\n',1)[1].split('\nstruct Capture {',1)[0]
    renderer_fixture = '\n'.join(line for line in renderer_fixture.splitlines() if not line.startswith('void native_pointer_presented'))
    renderer_fixture += '\n' + scope(fixture, 'void write_pixels(') + '\n}\n}\n'
    # Snapshot only the concurrently-owned compile unit in an isolated overlay.
    # Quoted includes continue to resolve via its original include directory.
    inputs = [renderer/f for f in ('gpu.cpp','at1_hse_midpoint.inc','gs.wgsl','blit.wgsl','window_ui.wgsl','hwdraw.wgsl')]
    frozen = {p: p.read_bytes() for p in inputs}
    original=frozen[inputs[0]].decode()
    overlaid=overlay_gpu(original)
    (work/'gpu.cpp').write_text(overlaid)
    if out := os.environ.get('AGENT_OUT_DIR'):
        rel=inputs[0].relative_to(ROOT)
        (Path(out)/'gpu-midpoint-scratch-binding.patch').write_text(''.join(difflib.unified_diff(
            original.splitlines(keepends=True),overlaid.splitlines(keepends=True),f'a/{rel}',f'b/{rel}')))
    (work/'at1_hse_midpoint.inc').write_bytes(frozen[inputs[1]])
    render_src = '#include "gpu.cpp"\n#include "at1_hse_midpoint.inc"\n'+base+renderer_fixture
    render_src += '#include "battle_hse_present_gpu.inc"\n'
    for symbol, name in [('kGsShader','gs.wgsl'), ('kBlitShader','blit.wgsl'),
                         ('kWindowUiShader','window_ui.wgsl'), ('kHwShader','hwdraw.wgsl')]:
        text = frozen[renderer/name].decode()
        assert ')HSE_SHADER"' not in text
        render_src += f'extern const char {symbol}[]=R"HSE_SHADER({text})HSE_SHADER";\n'
    (work/'renderer.cpp').write_text(render_src)
    exe = work/'present'
    subprocess.run(['g++', '-std=c++20', '-DPS2_GPU', '-O0', '-g0', '-mavx2', '-no-pie', '-pthread',
                    '-ffunction-sections', '-fdata-sections', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-Wl,--gc-sections', '-Wl,-rpath,'+str(wgpu.parent),
                    *['-I'+str(p) for p in (HERE, ROOT/'native', RT/'include', RT/'src', RT/'src/gs', sdk/'include', renderer)],
                    *map(str, [work/'transport.cpp', work/'renderer.cpp', *[renderer/(n+'.cpp') for n in
                              ('tiles','hwdraw','hwstat','at1_hd_textures')], wgpu]), '-l:'+xlib, '-o', str(exe)], check=True, timeout=180)
    assert all(p.read_bytes()==data for p,data in frozen.items()), 'concurrent compile inputs changed'
    print('bound:', *(f'{p.name}={hashlib.sha256(data).hexdigest()}' for p,data in frozen.items()),
          f'overlay={hashlib.sha256(overlaid.encode()).hexdigest()}')
    return exe


def expected_drawable(packet):
    rgba, _ = source_raster(packet)
    assert len(rgba) == WIDTH*HEIGHT*4
    field = bytearray(rgba + bytes(BACKDROP)*(WIDTH*(480-HEIGHT)))
    field[3::4] = b'\xff'*(WIDTH*480)
    for y in range(118,142):
        at = (y*WIDTH+170)*4
        assert field[at:at+3] != bytes(BACKDROP[:3]), 'foreground must actually hide the actor'
        field[at:at+40] = bytes((101,57,170,255))*10
    return bytes(field)


@pytest.mark.parametrize('case', ['qualified','missing-plate'])
def test_native_hse_midpoint_presents_or_falls_back(present_exe, retained_rows, tmp_path, case):
    left, right = rows_for_pair(retained_rows)
    a, b = (bytes.fromhex(row['packet']) for row in (left, right))
    expected = [expected_drawable(a), expected_drawable(b)]
    if case == 'qualified':
        expected.insert(1, expected_drawable(source_midpoint(a,b)))
        clean=bytes((*BACKDROP[:3],255))
        vacated=sum(expected[0][at:at+4]!=clean and expected[1][at:at+4]==clean
                    for at in range(0,len(expected[1]),4))
        assert vacated>100
        print(f'midpoint restores {vacated} vacated endpoint pixels to the opaque background')
    packet_file, output = tmp_path/'source.bin', tmp_path/'drawable.rgba'
    with packet_file.open('wb') as stream:
        for row, packet in [(left,a),(right,b),(left,source_midpoint(a,b))]:
            dma = row['dma']
            stream.write(struct.pack('<4I',row['source_frame'],dma['address'],dma['qwc'],dma['offset'])+packet)
    # X11 server and its authority files are isolated; no access to the user's desktop.
    env={k:v for k,v in os.environ.items() if not k.startswith(('PS2_','VK_')) and k not in ('DISPLAY','WAYLAND_DISPLAY','XAUTHORITY')}
    lavapipe=sorted(Path('/usr/share/vulkan/icd.d').glob('lvp_icd*.json'))
    if not lavapipe:
        pytest.fail('requires the Mesa software Vulkan ICD to avoid using a physical GPU')
    env.update(PS2_GPU_REPLAY_VERIFY='2', PS2_GPU_MIDPOINT_PRESENT='1', PS2_GPU_BACKEND='vulkan', PS2_GPU_FALLBACK='1',
               PS2_GPU_SUBMIT_THREAD='0', PS2_TILE_THREAD='0', PS2_RENDER_PERCENT='75', PS2_TILE='16',
               PS2_DECODE='0', PS2_DECODE_CACHE='0', PS2_PRESENT_MODE='fifo',
               ASAN_OPTIONS='detect_leaks=0:halt_on_error=1', UBSAN_OPTIONS='print_stacktrace=1',
               AT1_HSE_PRESENT_CASE=case, XDG_RUNTIME_DIR=str(tmp_path), XDG_CACHE_HOME=str(tmp_path/'cache'),
               VK_DRIVER_FILES=str(lavapipe[0]))
    proc = subprocess.run(['xvfb-run','-a','-s','-screen 0 640x480x24',str(present_exe),str(packet_file),str(output)],
                          env=env,capture_output=True,text=True,timeout=90)
    log=proc.stdout+proc.stderr
    assert proc.returncode==0,log
    assert 'Validation Error' not in log and 'runtime error:' not in log, log
    print(log)
    data=output.read_bytes()
    assert len(data)==len(expected)*WIDTH*480*4
    for i, want in enumerate(expected):
        got=data[i*len(want):(i+1)*len(want)]
        changed=[p//4 for p in range(0,len(want),4) if got[p:p+4]!=want[p:p+4]]
        assert not changed, (i,len(changed),[(p%WIDTH,p//WIDTH,got[p*4:p*4+4].hex(),want[p*4:p*4+4].hex()) for p in changed[:8]])
    print(f'{case}: independent oracle verified {len(expected)} complete 640x480 native drawable images')


def test_retained_hse_witness_cannot_authorize_a_full_scene(retained_rows):
    # The retained archive contains an exact packet/DMA observation, no owned
    # surrounding submissions or presented fields for the pair.
    assert len(rows_for_pair(retained_rows)) == 2
    with ZipFile(os.environ['HSE_WITNESS_ZIP']) as archive:
        scene=json.loads(archive.read('scene.json'))
    assert not scene['replay_enabled'] and not scene['available']
    assert {'background-draw','slot0-draw','camera-replay','resource-lifetimes','complete-GS-state','actor-generations'} <= set(scene['missing'])
    assert all(not row.get('gif_cpu') for row in rows_for_pair(retained_rows))
