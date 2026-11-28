"""Production DMA/PATH3/GIF/GS assembly; no raster, GPU or presentation."""
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess
from zipfile import ZipFile

import pytest

from test_gpu_present_ack import scope
from test_native_packet_transport import ROOT, RT, production_transport_source

HERE = Path(__file__).resolve().parent
FLAGS = ['-std=c++20', '-DPS2_GPU', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-no-pie',
         '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
         '-I'+str(RT/'include'), '-I'+str(RT/'src'), '-I'+str(RT/'src/gs'), '-I'+str(ROOT/'native')]


def source():
    cpu = production_transport_source()
    gs = (RT/'src/gs/gs.cpp').read_text()
    system = (RT/'src/system.cpp').read_text()
    gs_slice = gs[gs.index('static bool try_source_geometry('):]
    signatures = ('static bool try_source_geometry(', 'static inline void kick(', 'static inline void vertex(',
                  'void write(std::uint32_t reg,',
                  'static inline void packed_one(', 'void write_packed(std::uint32_t reg,',
                  'void write_packed_run(const std::uint8_t *data,', 'static bool native_geometry_slot_available(',
                  'bool draw_path1_untextured_triangles(', 'void write_atlas_rectangle(', 'void write_atlas_quad(',
                  'static void write_packed_generic(std::uint32_t reg, const Reg128 &q) {')
    # Include the attributes on the three inline functions; the bodies are unmodified.
    sequence = next(line for line in gs_slice.splitlines() if line.startswith('static const char *const g_gsseq'))
    def top_level(sig):
        start=gs_slice.index(sig)
        # Numeric digit separators in the GS register table aren't character literals.
        return gs_slice[start:gs_slice.index('\n}',start)+2]
    extracted = sequence+'\n'+'\n'.join(('[[gnu::always_inline]] ' if sig.startswith('static inline') else '')
                                        +top_level(sig) for sig in signatures)
    extracted = extracted.replace('bool draw_path1_untextured_triangles(', 'static bool actual_path1_triangles(')
    extracted += """
bool draw_path1_untextured_triangles(const std::uint8_t *data,unsigned corners) {
    if (!actual_path1_triangles(data,corners)) return false;
    ++gpu::hip_commits;
    return true;
}
"""
    cpu = re.sub(r'^struct State .*?\}g_state;$', 'State g_state{};', cpu, flags=re.M)
    cpu = re.sub(r'\btrace\b', 'fixture_trace', cpu)
    trace = gs[gs.index('namespace trace {\n\nconst char *spec()'):gs.index('\nnamespace at1_title_backdrop {\nnamespace {')]
    gs_boundary = (HERE/'battle_hse_gif_gs.inc').read_text().replace('/* ACTUAL_DRAW_TRACE */', trace)
    field_begin = gs.index('namespace {\nnamespace field=at1_backdrop::field_motion;')
    field_end = gs.index('\nstatic void write_packed_generic(std::uint32_t reg, const Reg128 &q) {', field_begin)
    field = gs[field_begin:field_end]
    cpu = cpu[:cpu.index('void write(unsigned reg,')] + gs_boundary + extracted + '\n' + field + '\n' + cpu[cpu.index('void write_image('):]
    # Use the actual kGif dispatch statements for an ordinary HSE trailer.
    # This fixture doesn't install a backdrop or an ordered particle lease.
    vu = re.search(r'case gs::queue::kGif: (gif::[^;]+;)', system)
    render = scope(gs, 'case queue::kGif: {')
    draw = re.search(r'^\s*(?:else )?(gif::render_queued\([^;]+;)', render, re.M)
    assert vu and draw
    cpu, n = re.subn(r'if\(vu\)ps2::gif::transfer_queued[^\n]+',
                     f'auto h=ps2::gs::queue::Header{{item.type, unsigned(item.bytes.size()),item.arg0,item.arg1}};'
                     f'const auto *payload=item.bytes.data();if(vu)ps2::{vu[1]}else ps2::{draw[1]}}}', cpu)
    assert n == 1
    csr = gs[gs.index('void write_privileged('):].split('case 0x1000:',1)[1].split('case 0x1010:',1)[0]
    cpu = cpu.replace('struct Item {', 'struct Header {unsigned type, bytes, arg0, arg1;};\nstruct Item {')
    cpu = cpu.replace('kGifReset,kGifScene,kGifAtlas}', 'kGifReset,kGifScene,kGifAtlas,kSoftReset}')
    cpu = cpu.replace('bool native_sprite_ready(){', '''
std::uint64_t g_csr{};
unsigned g_finish_pending{},g_finish_queued{};
bool trace_finish(){return false;}
unsigned frame_count(){return 0;}
void raise(unsigned){}
void soft_reset(){g_state={};++g_setup_generation;}
void csr_reset(std::uint64_t value){switch(0x1000){case 0x1000:'''+csr+'''}}
bool native_sprite_ready(){''')
    cpu = cpu.replace('else {if(vu){ps2::gif::drop_held();', '''
  else if(item.type==ps2::gs::queue::kSoftReset){
    if(vu)ps2::gs::queue::post(item.type,item.arg0,item.arg1,nullptr,0);
    else ps2::gs::soft_reset();
  }
  else {if(vu){ps2::gif::drop_held();''')
    for sig in ('std::array<std::uint8_t,80> packet(', 'void stage(unsigned offset,', 'std::vector<std::pair<unsigned,std::uint64_t>> expected('):
        cpu = cpu.replace(sig, '[[maybe_unused]] '+sig)
    committed_particle = scope((RT/'src/gs/gif.cpp').read_text(), 'void apply_committed_state(')
    committed_particle += '\n' + scope((RT/'src/gs/gif.cpp').read_text(), 'bool offer(transport::Stamp')
    committed_particle = ('\nnamespace ps2::gs::battle_particle_ordered {\n' + committed_particle + '\n}\n')
    return ('#define AT1_PACKET_TRANSPORT_HELPERS_ONLY\n#include "gs/gs.hpp"\n#include "ps2/os.hpp"\n#include <sstream>\n'
            'namespace ps2::vu { std::uint32_t g_trace_vu1_pc; void trace_dump(const char *){std::abort();} }\n'
            +cpu+committed_particle+(HERE/'battle_hse_gif_cpu.inc').read_text())


@pytest.fixture(scope='module')
def executable(tmp_path_factory):
    work = tmp_path_factory.mktemp('production-hse-gif')
    unit = work/'test.cpp'
    unit.write_text(source())
    exe = work/'test'
    subprocess.run(['g++', *FLAGS, str(unit), '-o', str(exe)], check=True, timeout=120)
    return exe


def run(exe, *args):
    env = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
    env['ASAN_OPTIONS'] = 'detect_leaks=0:halt_on_error=1'
    p = subprocess.run([str(exe), *map(str,args)], env=env, capture_output=True, text=True, timeout=45)
    assert p.returncode == 0, p.stdout+p.stderr
    for line in p.stdout.splitlines():
        if not line.startswith('{'):
            print(line)
    return {row['scenario']:row['battle_hse'] for row in map(json.loads,
            (line for line in p.stdout.splitlines() if line.startswith('{')))}


def test_production_hse_gif(executable):
    cases = run(executable)
    assert cases.keys() == {'image_first', 'adc3', 'adc34'}
    for case, report in cases.items():
        assert report['dma_joined'] == 1 and report['gif_identity_proven'] is False and report['gpu_identity_proven'] is False
        row, = report['packets']
        assert row['dma']['offset'] == (0 if case == 'image_first' else 176)
        if case == 'image_first':
            assert row['gif_cpu'] is None
        else:
            cpu = row['gif_cpu']
            assert cpu['prim'] == 4 and cpu['epoch'] > 0
            assert [k['xyz2_ordinal'] for k in cpu['kicks']] == ([4] if case == 'adc3' else [])
            if case == 'adc3':
                assert cpu['kicks'][0]['vertices'][2][:6] == [0x6c10, 0x7210, 0x4324, 103, 203, 0x83828180]


def test_trailer_ring(tmp_path):
    exe=tmp_path/'ring'
    subprocess.run(['g++', *FLAGS, str(HERE/'battle_hse_gif_ring_cpu.cpp'), str(RT/'src/gs/queue.cpp'),
                    '-pthread', '-o', str(exe)], check=True, timeout=90)
    subprocess.run([str(exe)], check=True, timeout=20)


def test_exact_private_packets(executable, tmp_path):
    path = os.environ.get('HSE_WITNESS_ZIP')
    if not path:
        pytest.skip('set HSE_WITNESS_ZIP to the exact private retained capture')
        return
    with open(path,'rb') as f:
        assert hashlib.file_digest(f,'sha256').hexdigest() == '7d949d169e374f37e6c08b5ebf42c92ddac5b51aecdd4e6d79f5eabec9ca6472'
    with ZipFile(path) as z:
        rows = [r for r in json.loads(z.read('scene.json'))['battle_hse']['packets'] if r['dma']]
    assert [r['source_frame'] for r in rows] == [30189,30380,30381]
    packets = tmp_path/'private-packets.bin'
    with packets.open('wb') as f:
        for r in rows:
            p = bytes.fromhex(r['packet'])
            d = r['dma']
            assert len(p) == 176 and struct.unpack_from('<QQ',p) == (0xa0aa400000008001,0xffffff5353535316)
            f.write(struct.pack('<8I', r['source_frame'], d['address'], d['qwc'], d['offset'], r['actor_id'], r['resource'], r['cel'], r['ordinal'])+p)
    run(executable,packets)
