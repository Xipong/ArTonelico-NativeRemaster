"""Production HSE attribution at the native scene and queue boundaries (CPU only)."""
import hashlib
import json
import os
import shlex
import struct
import subprocess
from zipfile import ZipFile

import pytest
from rendering.effects.test_battle_hse_gif import HERE, ROOT, RT, source
from rendering.presentation.test_gpu_present_ack import scope


def build_exe(tmp):
    sdk = ROOT/'tests/vendor/wgpu-native'
    gpu = RT/'src/gs/gpu'
    transport = source().split('#include "gpu/setup.hpp"', 1)[0]
    seam = 'void draw(State &s,const Vertex *vertices,int needed) {'
    assert transport.count(seam) == 1
    transport = transport.replace(seam, 'void fixture_draw(const State &,const Vertex *,int);\n'+seam+
                                  '\n    fixture_draw(s,vertices,needed);')
    transport = transport.replace('void texflush(){}', 'void texflush();')
    dummy_read = 'std::uint32_t read_pixel(std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t,std::uint32_t){std::abort();}'
    assert transport.count(dummy_read) == 1
    transport = transport.replace(dummy_read, '')
    band = 'bool draw_authored_rgb24_band(const State &, const Vertex *, std::span<const std::uint8_t>,bool)'
    transport = transport.replace(band+' { std::abort(); }', band+';')
    # GIF-only fixtures stub Qmap; here gpu.cpp supplies the same symbol.
    qmap = scope(transport, 'bool draw_native_qmap_kick(')
    transport = transport.replace(qmap, qmap.split('{', 1)[0].rstrip() + ';', 1)
    gs = (RT/'src/gs/gs.cpp').read_text()
    begin = gs.index('std::uint32_t g_off32[')
    tables = gs[begin:gs.index('void raise(std::uint32_t bit)', begin)]
    (tmp/'hse_scene_memory.inc').write_text(
        '\nnamespace ps2::gs {\nalignas(64) std::uint8_t g_memory[kMemorySize];\n' + tables + '\n'
        + '\n'.join(scope(gs, sig) for sig in ('std::uint32_t bits_per_pixel(', 'std::uint8_t *memory(',
                      'void swizzle_tables(', 'std::uint32_t address32(', 'void mip_levels(',
                      'std::uint32_t read_pixel(', 'void write_pixel(')) + '\n}\n')
    (tmp/'transport.cpp').write_text(transport + '\n#include "battle_hse_raster_cpu.inc"\n')
    (tmp/'renderer.cpp').write_text('#include "battle_hse_raster_gpu.inc"\n')
    exe = tmp/'fixture'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'clang++')), '-std=c++20', '-DPS2_GPU', '-O1', '-g0',
                    '-no-pie', '-pthread', '-ffunction-sections', '-fdata-sections', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-Wl,--gc-sections',
                    *['-I'+str(p) for p in (tmp, HERE, ROOT/'native', RT/'include', RT/'src', RT/'src/gs',
                                            RT.parent/'engine/include', sdk/'include')],
                    *map(str, [tmp/'transport.cpp', tmp/'renderer.cpp', gpu/'at1_hd_textures.cpp']),
                    '-o', str(exe)], check=True, timeout=180)
    return exe


@pytest.fixture(scope='module')
def raster_exe(tmp_path_factory):
    return build_exe(tmp_path_factory.mktemp('hse-raster'))


def run(exe, case, post=0, packet=None, diagnostics=None):
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env.update(PS2_GPU_SUBMIT_THREAD=str(post), PS2_TILE_THREAD='0', ASAN_OPTIONS='detect_leaks=0:halt_on_error=1')
    env['UBSAN_OPTIONS'] = 'print_stacktrace=1'
    if diagnostics:
        env.update(diagnostics)
    proc = subprocess.run([str(exe), case, *([str(packet)] if packet else [])], env=env,
                          capture_output=True, text=True, timeout=30)
    assert proc.returncode == 0, proc.stdout+proc.stderr
    reports = [json.loads(line)['battle_hse']['packets'][0]['gif_cpu'] for line in proc.stdout.splitlines() if line.startswith('{')]
    records = [json.loads(line.removeprefix('[gs-raw] ')) for line in proc.stderr.splitlines() if line.startswith('[gs-raw] ')]
    return reports, records


@pytest.mark.parametrize('case,post', [('split',0), ('split',1), ('split',2), ('adc3',0), ('adc4',0), ('adc34',0),
    ('carry',0), ('carry',1), ('never',0), ('culled',0), ('failed',0), ('stale',1), ('unowned',0)])
def test_production_native_scene_attribution(raster_exe, case, post):
    (first, last), _ = run(raster_exe, case, post)
    if case == 'unowned':
        assert first is None and last is None
        return
    kicks = last['kicks']
    assert [k['xyz2_ordinal'] for k in kicks] == {'adc3':[4], 'adc4':[3], 'adc34':[]}.get(case,[3,4])
    rasters = [k['raster'] for k in kicks]
    for i, r in enumerate(rasters):
        assert r['present_proven'] is False
        status = {'culled':'culled','failed':'failed','stale':'stale'}.get(case,'completed')
        if case == 'carry' and i == 1:
            status = 'failed'  # first callback's Success cannot complete the other owner
        assert r['status'] == status
        assert r['queue_completion_proven'] == (status == 'completed')
        if case == 'culled':
            assert r['command'] is None
            continue
        c = r['command']
        assert c['kind'] == 0 and c['shape_words'][1] & 255 == 0
        assert tuple(len(c[k]) for k in ('shape_words','setup_words','param_words')) == (28,40,64)
        assert c['shape_word'] in range(c['batch_first_word'], c['batch_first_word']+28*c['batch_count'], 28)
        assert c['param_words'][1] == c['batch_first_word']
        assert c['depth'] == ('never' if case == 'never' else 'disabled')
    if case in ('split','carry'):
        a,b = [r['command'] for r in rasters]
        if case == 'split':
            assert a['submission'] == b['submission'] and a['index'] < b['index']
            assert b['shape_word'] == a['shape_word'] + 28
        else:
            assert (a['submission'],b['submission']) == (1,2)
            assert b['shape_word'] == b['batch_first_word']
    if case in ('split','carry','failed','stale'):
        assert all(k['raster']['status']=='appended' for k in first['kicks'])


@pytest.mark.parametrize('retired,value', [('PS2_DRAW_RANGE','1,1'), ('PS2_DRAW_SKIP','0,1'), ('PS2_GPU_SKIP','raster')])
def test_retired_skip_environment_leaves_native_trace_intact(raster_exe, retired, value):
    (_, last), records = run(raster_exe, 'split', post=1, diagnostics={
        'PS2_TRACE_DRAWS':'77', 'PS2_TRACE_VERTS':'0,1', retired:value,
    })
    assert [(r['render_frame'], r['primitive'], r['admitted_by_draw_filter']) for r in records] == [(77,0,True),(77,1,True)]
    assert [k['xyz2_ordinal'] for k in last['kicks']] == [3,4]
    assert all(k['raster']['status']=='completed' for k in last['kicks'])


@pytest.fixture
def retained_rows():
    path = os.environ.get('HSE_WITNESS_ZIP')
    if not path:
        pytest.skip('set HSE_WITNESS_ZIP to the exact private retained capture')
        return
    with open(path, 'rb') as stream:
        assert hashlib.file_digest(stream, 'sha256').hexdigest() == '7d949d169e374f37e6c08b5ebf42c92ddac5b51aecdd4e6d79f5eabec9ca6472'
    with ZipFile(path) as archive:
        rows = [r for r in json.loads(archive.read('scene.json'))['battle_hse']['packets'] if r['dma']]
    assert [r['source_frame'] for r in rows] == [30189,30380,30381]
    return rows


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



def rows_for_pair(rows):
    # The two consecutive observations are the same part of cel 10 with
    # identical material/UV. The cel-11 row is not a compatible endpoint.
    left, right = rows[1:]
    assert right['source_frame'] == left['source_frame'] + 1
    for key in ('scratch_epoch','battle','actor','actor_id','side','resource','cel','ordinal','part_count','part','writer_pc'):
        assert left[key] == right[key], key
    a, b = (vertices(bytes.fromhex(row['packet'])) for row in (left, right))
    assert [v[3:] for v in a] == [v[3:] for v in b]
    return left, right



def check_retained_rows(exe, rows, tmp_path):
    pair = rows_for_pair(rows)
    for i, row in enumerate(rows):
        dma = row['dma']
        data = bytes.fromhex(row['packet'])
        assert len(data) == 176 and struct.unpack_from('<QQ', data) == (0xa0aa400000008001, 0xffffff5353535316)
        expected = vertices(data) if row in pair else None
        packet = tmp_path/f'{i}.bin'
        packet.write_bytes(struct.pack('<4I', row['source_frame'],dma['address'],dma['qwc'],dma['offset'])+data)
        (_, end), _ = run(exe, 'retail', post=i, packet=packet)
        assert [k['xyz2_ordinal'] for k in end['kicks']] == [3,4]
        if expected is not None:
            for kick, triangle in zip(end['kicks'], (expected[:3], expected[1:]), strict=True):
                assert [tuple(v[:6]) for v in kick['vertices']] == [(*v, 0x80808080) for v in triangle]
        assert all(k['raster']['status']=='completed' for k in end['kicks'])
        for j, kick in enumerate(end['kicks']):
            assert kick['raster']['queue_completion_proven'] and not kick['raster']['present_proven']
            cmd = kick['raster']['command']
            assert cmd['batch_count']==4
            assert cmd['shape_word']-cmd['batch_first_word']==28*(j+(2 if dma['offset']>=176 else 0))


def test_private_retained_hse_rows(raster_exe, retained_rows, tmp_path):
    check_retained_rows(raster_exe, retained_rows, tmp_path)


def test_retained_hse_witness_cannot_authorize_a_full_scene(retained_rows):
    # The retained archive contains an exact packet/DMA observation, no owned
    # surrounding submissions or presented fields for the pair.
    assert len(rows_for_pair(retained_rows)) == 2
    with ZipFile(os.environ['HSE_WITNESS_ZIP']) as archive:
        scene=json.loads(archive.read('scene.json'))
    assert not scene['replay_enabled'] and not scene['available']
    assert {'background-draw','slot0-draw','camera-replay','resource-lifetimes','complete-GS-state','actor-generations'} <= set(scene['missing'])
    assert all(not row.get('gif_cpu') for row in rows_for_pair(retained_rows))
