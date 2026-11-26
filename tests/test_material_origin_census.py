"""Private census: authenticate source bytes and observe the real GPU consumer."""
from collections import Counter
from hashlib import sha256
import os
from pathlib import Path
import subprocess
import sys

import pytest

from test_battle_particle_source import case_input
from run_pc_scene_wgpu import G, R, ROOT, painter_sources

sys.path.insert(0, str(ROOT/'tools'))
from instrument_material_origin_census import ASSETS, GPU, inputs


def census_rows(text):
    return [dict(word.split('=', 1) for word in line.split()[1:])
            for line in text.splitlines() if line.startswith('[material-census] ')]


def test_source_bytes_journal(tmp_path):
    default_data = ROOT.parents[1] / 'builds/ArTonelicoNative/private/game-data/retail-2f0a3fe2-components'
    if not os.getenv('AT1_EFFECT_DATA'):
        if not (default_data/'boot.elf').is_file():
            pytest.skip('requires source-bound retail components')
        # case_input authenticates the exact RPK member and pinned retail ELF.
        with pytest.MonkeyPatch.context() as patch:
            patch.setenv('AT1_EFFECT_DATA', str(default_data))
            _, payload, content = case_input(tmp_path)
    else:
        _, payload, content = case_input(tmp_path)
    original, diagnostic = inputs(ROOT)[ASSETS]
    assert diagnostic != original
    source = tmp_path/'patched_ingress.cpp'
    source.write_text(diagnostic)
    harness = tmp_path/'observe.cpp'
    harness.write_text(r'''
#include "at1_native_effect_assets.hpp"
#include "ps2/memory.hpp"
#include <cassert>
#include <fstream>
#include <iterator>
#include <vector>
namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{};
std::uint64_t frame = 30000;
std::uint64_t frame_count() { return frame; }
}
int main(int argc,char **argv) {
    assert(argc==2);
    using namespace ps2;
    namespace asset = ps2::at1_native_effect_assets;
    std::ifstream in(argv[1], std::ios::binary);
    const std::vector<std::uint8_t> content{std::istreambuf_iterator<char>(in),{}};
    assert(content.size()==0x4440);
    constexpr auto desc=0xadeae0u+231*0x140, sp=0x1f00000u, src=0x1000000u;
    std::copy(content.begin(),content.end(),g_ram+src);
    g_ram[sp]=0x40; g_ram[sp+1]=0x44;
    Cpu c{};
    c.r[4].d[0]=c.r[18].d[0]=src;
    c.r[5].d[0]=c.r[17].d[0]=desc;
    c.r[6].d[0]=3; c.r[29].d[0]=sp; c.r[31].d[0]=0x10cafc;
    asset::foreign_tim(c);
    assert(asset::session().lookup_rgba({231}));
    asset::foreign_tim(c); // immutable duplicate
    c.r[31].d[0]=0x123456; // same bytes, unauthenticated caller
    g_ram[src+44]^=1;
    asset::foreign_tim(c);
    c.r[31].d[0]=0x10cafc;
    frame=33156; // authenticated, but future data isn't part of this run
    asset::foreign_tim(c);
}
''')
    exe = tmp_path/'material-origin'
    subprocess.run([os.getenv('CXX','clang++'), '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', R/'include',
                    source, harness, '-o', exe], check=True, timeout=90)
    journal = tmp_path/'assets.raw'
    e = {**os.environ, 'AT1_MATERIAL_CENSUS':'33147:33155', 'AT1_MATERIAL_CENSUS_FILE':str(journal)}
    rows = census_rows(subprocess.run([exe, payload],env=e,check=True,capture_output=True,text=True,timeout=30).stderr)
    assert rows == [dict(kind='asset',ee='30000',id='231',ra='10cafc',format='TIM2',bytes=str(len(content)),
                         sha256=sha256(content).hexdigest(),stored='1',offset='0')]
    assert journal.read_bytes() == content
    # Exclusive output: diagnostics must not erase the existing original source file.
    second = subprocess.run([exe, payload],env=e,check=True,capture_output=True,text=True,timeout=30)
    assert census_rows(second.stderr)[0] == {'gap':'asset-file-not-open'}
    assert journal.read_bytes() == content


def test_render_census_keeps_real_decode_and_raster(tmp_path):
    sdk = Path(os.environ.get('AT1_LINUX_WGPU_ROOT',
                              '/home/xipong/agent-work-main/toolchains/ps2-native-deps/linux-x64/wgpu-native-v29.0.1.1'))
    lib = sdk/'lib/libwgpu_native.so'
    if not lib.is_file():
        pytest.skip('requires native Linux WGPU SDK')
    gpu = tmp_path/'gpu-census.cpp'
    gpu.write_text(inputs(ROOT)[GPU][1])
    control = (ROOT/'tests/decode_batch_wgpu.cpp').read_text().replace('"gs/gpu/gpu.cpp"','"gpu-census.cpp"',1)
    # Real WGPU witness with the EE already ahead and a marker advance at submit.
    control = control.replace('    write_state(input, 1, seed);', '''    write_state(input, 1, seed);
    tail_trace::source_frame = 33150;
    if (variant == "--starved") while (ps2::at1_material_origin_census::render_row()) {}
''', 1)
    control = control.replace('    submit();', '    tail_trace::source_frame = 33151;\n    submit();', 1)
    fixture = tmp_path/'decode.cpp'
    fixture.write_text(control)
    engine = ROOT/'upstream/runtime/engine'
    exe = tmp_path/'decode-with-census'
    bounds, *renderer = painter_sources(tmp_path)[1:]
    bounds.write_text(bounds.read_text().replace('std::uint64_t frame_count(){return 0;}',
                                                'std::uint64_t frame_count(){return 34000;}'))
    subprocess.run([os.getenv('CXX','clang++'),'-std=c++20','-O1','-ffp-contract=off','-DPS2_GPU',
                    '-ffunction-sections','-fdata-sections','-pthread',
                    *['-I'+str(p) for p in (G,R/'src',R/'include',ROOT/'native',engine/'include',sdk/'include')],
                    fixture, bounds, *renderer, G/'authored_painter.cpp',
                    *(engine/name for name in ('wgpu_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp','wgpu_effect.cpp', 'scene_renderer.cpp','hse_geometry.cpp')),
                    '-Wl,--gc-sections',str(lib),'-Wl,-rpath,'+str(lib.parent),'-o',exe],check=True,timeout=240)
    e = {k:v for k,v in os.environ.items() if not k.startswith(('PS2_', 'AT1_'))}
    e.update(XDG_RUNTIME_DIR=str(tmp_path), XDG_CACHE_HOME=str(tmp_path/'cache'), PS2_GPU_BACKEND='vulkan',
             PS2_GPU_FALLBACK='1', PS2_TILE_THREAD='0', PS2_GPU_SUBMIT_THREAD='0', PS2_SCALE='1', PS2_DECODE_CACHE='0',
             AT1_MATERIAL_CENSUS='33150:33151')

    def observe(variant='default', physical=3, **env):
        result = subprocess.run([exe, variant], env={**e, **env}, check=True,
                                capture_output=True, text=True, timeout=120)
        assert f'PASS decode requests=18 physical={physical}' in result.stdout
        return census_rows(result.stderr)

    def check(rows, source, physical=3, *, starved=False):
        assert [r['gap'] for r in rows if 'gap' in r] == (['render-row-limit'] if starved else [])
        submits = [r for r in rows if r.get('kind') == 'submit']
        assert len(submits) == 1
        submit = submits[0]
        assert (submit['source'], submit['marker'], submit['ee']) == (source, '33151', '34000')
        serial = submit['serial']
        assert {r['serial'] for r in rows if 'serial' in r} == {serial}
        commands = [r for r in rows if r.get('kind') == 'command']
        assert [int(r['command']) for r in commands] == list(range(int(submit['commands'])))
        active = Counter(r['pipeline'] for r in commands if r['active'] == '1')
        assert active['decode'] == physical and active['raster'] == 2 and active['load_clut'] > 0
        loads = {r['to'] for r in rows if r.get('kind') == 'clut' and r['active'] == '1'}
        decode = [r for r in rows if r.get('kind') == 'decode']
        indexed = [r for r in decode if r['psm']=='1b']
        assert len(decode)==18 and len(indexed)==2 and {r['slot'] for r in indexed}==loads
        readers = [r for r in rows if r.get('kind') == 'reader']
        if starved:
            assert not readers
        else:
            assert {(r['marker'], r['ee']) for r in readers} == {('33150', '34000')}
            setups = {(r['setup'], r['slot']) for r in readers if r['new_decode'] == '1'}
            assert all((r['setup'], r['slot']) in setups for r in decode)
        return serial

    serial = check(observe(PS2_NO_LIMIT='1'), '0')
    check(observe('--scalar', 18, PS2_DECODE_BATCH='0', AT1_RENDER_TAIL_TRACE='33151:33151'), '33151', 18)
    # Malformed tail window falls back to the GPU timing trace's EE context,
    # which must not be promoted to authoritative source by the census.
    check(observe(AT1_RENDER_TAIL_TRACE='33150:33150,33151:33151', AT1_GPU_LIVE_TRACE_MS='60000'), '0')
    check(observe(AT1_MATERIAL_CENSUS='', AT1_MATERIAL_CENSUS_SERIAL=serial), '0')
    assert not observe(AT1_MATERIAL_CENSUS_SERIAL='18446744073709551615')
    assert not observe(AT1_MATERIAL_CENSUS_SERIAL=f'{serial}:{serial}')
    check(observe('--starved'), '0', starved=True)
