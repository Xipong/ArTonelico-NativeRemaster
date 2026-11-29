"""Retail descriptor/source binding and the production whole-image GPU producer."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import inspect_title_strip_sources as retail
import instrument_menu_keyboard_units as menu
from test_pc_scene_sprite_owner import scope


@pytest.fixture
def elf():
    name = os.environ.get('AT1_ELF')
    if not name:
        pytest.skip('set AT1_ELF to the pinned retail executable')
    assert name
    return retail.Source(Path(name).read_bytes())


def test_authenticated_title_instrumentation(elf):
    name = os.environ.get('AT1_TITLE_AOT') or os.environ.get('AT1_GENERATED')
    if not name:
        pytest.skip('set AT1_TITLE_AOT to the pinned pre-menu AOT')
    assert name
    raw = (Path(name) / 'unit_000D.cpp').read_text()
    source = menu.transform_unit('unit_000D.cpp', raw)
    result = menu.bind_title_backdrop(source)
    assert result.count('::arm(c,') == 3 and result.count('::finish(c)') == 3
    assert [line for line in source.splitlines() if '0x001351ACu' in line] == [
        line for line in result.splitlines() if '0x001351ACu' in line]
    # The real sprite packet calls, including both identical-color sprites
    # in the transition, stay in source sequence; no menu/other function is rewritten.
    assert [line for line in source.splitlines() if '0x00111844u' in line] == [
        line for line in result.splitlines() if '0x00111844u' in line]
    assert elf.word(0x1345d0) >> 26 == 3
    # Real DMA packet structure, not a guessed row-major RGB buffer.
    assert [elf.word(pc) for pc in (0x134eb0, 0x134eb8, 0x134fc4, 0x134fc8, 0x134fcc, 0x134fdc)] == [
        0x24050010, 0x24060010, 0x8faf0000, 0x024f9021, 0x26100001, 0x26730001]
    with pytest.raises(ValueError, match='complete menu keyboard source drift'):
        menu.transform_unit('unit_000D.cpp', raw.replace('L_001346DC:', 'L_001346DD:'))


def test_title_source_and_gpu_producer(tmp_path, elf):
    gpu = ROOT / 'upstream/runtime/runtime/src/gs/gpu'
    src = (gpu / 'gpu.cpp').read_text()


    # Feed original descriptor initializer results into production admission.
    # Bytes are synthetic; they are never taken from or written to the media.
    stores = []
    for row in retail.descriptors(elf, (3, -2))[0]:
        d = int(row['descriptor'], 16)
        for off, key in [(16, 'uv0_12_4'), (32, 'xy0_12_4'), (48, 'uv1_12_4'), (64, 'xy1_12_4')]:
            for j, v in enumerate(row[key]):
                stores.append(f'put({d+off+j*4},{v}u);')
        stores.append(f'put({d+80},1);')
    header = r'''
#include "gpu.hpp"
#include "hwdraw.hpp"
#include "at1_hd_textures.hpp"
#include <algorithm>
#include <atomic>
#include <cassert>
#include <memory>
#include <string>
#include <vector>
namespace ps2::gs::gpu {
Mode g_mode=Mode::primary;
void* g_device=reinterpret_cast<void*>(1);
struct { bool configured; } g_bench{};
struct { bool active; } g_image{};
struct { bool enabled() const { return false; } } g_hd;
void* g_profile_out{};
unsigned g_setup_generation{};
unsigned emissions{};
void emit_all(){}
'''
    test = (header + scope(src, 'struct TitleBackdrop {') + ' g_title_backdrop;\n'
            + scope(src, 'static std::optional<::at1::wgpu_scene::RGB24WholeLayer> title_whole_coat()') + '\n'
            + r'''
struct Dispatch { State s; std::array<Vertex,2> v; std::shared_ptr<const at1::hd::Image> image;
                  std::optional<::at1::wgpu_scene::RGB24WholeLayer> coat; };
std::vector<Dispatch> draws;
void draw(const State &s,const Vertex *v,int n) {
    assert(n==2 && g_title_backdrop.batch); ++emissions;
    draws.push_back({s,{v[0],v[1]},g_title_backdrop.batch,title_whole_coat()});
}
'''+ scope(src, 'void emit_title(') + '\n'
            + src[src.index('bool prepare_title('):src.index('void image_begin(const State &s)')]
            + r'''
void run() {
    using namespace at1_title_backdrop;
    constexpr unsigned base=0x100000, sp=0x700000, packet=0x710000;
    std::vector<std::uint8_t> ram(0x1000000);
    const auto put=[&](unsigned a,unsigned v){ std::memcpy(ram.data()+a,&v,4); };
    put(sp+72,0x134ca0); put(sp+96,0x2d34f0); put(sp+128,0x2d3520);
    put(0x58e058,base); put(0x58e05c,0x3000);
    constexpr std::uint64_t tex=0x3000ull | (10ull<<14) | (1ull<<20) | (10ull<<26) | (5ull<<30);
    put(0xadec40,std::uint32_t(tex)); put(0xadec44,std::uint32_t(tex>>32));
'''+ '\n'.join(stores) + r'''
    put(0xc3ee28,64); put(0xc3ee30,0x604020);
    const unsigned front=base+0x183640, back=base+0x6b640;
    ram[back]=9; ram[front]=17; ram[front+rgb_bytes-1]=31;
    const auto chain=[&](unsigned addr, unsigned src, unsigned rows, unsigned y, std::uint64_t bp){
        const auto qword=[&](std::uint64_t low,std::uint64_t high=0){
            std::memcpy(ram.data()+addr,&low,8); std::memcpy(ram.data()+addr+8,&high,8); addr+=16;
        };
        qword(0x10000003); qword(0x1000000000000002,0xe);
        qword((1ull<<56)|(10ull<<48)|(bp<<32),0x50); qword(16ull|(16ull<<32),0x52);
        for(unsigned i=0;i<rows*40;++i){
            qword(0x10000004); qword(0x1000000000000002,0xe);
            qword((std::uint64_t(y+i/40*16)<<48)|(std::uint64_t(i%40*16)<<32),0x51);
            qword(0,0x53); qword(0x0800000000000030ull|(i+1==rows*40 ? 0x8000 : 0));
            qword((std::uint64_t(src+i*768)<<32)|0x30000030);
        }
        qword(0x70000000);
    };
    for(unsigned i=0;i<14;++i){
        chain(base+0x34a00+i*7936,back+i*61440,2,0,0x3000);
        chain(base+0x4fc00+i*7936,front+i*61440,2,0,0x3000);
    }
    chain(base+0x1a500,front,28,448,0);
    SourceCheck check;
    const auto p=from_source(ram,sp,packet,true,false,&check);
    assert(check==SourceCheck::ready);
    assert(p.count==2 && p.layers[0].rgb.data()==ram.data()+back && p.layers[1].rgb.data()==ram.data()+front);
    assert(p.layers[0].rgba==0x80808080 && p.layers[1].rgba==0x40604020);
    assert(p.x==1731*16 && p.y==1822*16 && p.tex0==tex);
    assert(!from_source(ram,sp,packet,false,false,&check).count && check==SourceCheck::alpha);
    assert(!from_source(ram,sp,ram.size()-4,true,false,&check).count && check==SourceCheck::bounds);
    put(sp+128,0x2d3524);
    assert(!from_source(ram,sp,packet,true,false,&check).count && check==SourceCheck::unrelated);
    put(sp+128,0x2d3520);
    put(0x58e058,0xfffff0);
    assert(!from_source(ram,sp,packet,true,false,&check).count && check==SourceCheck::image);
    put(0x58e058,base);
    put(0xadec40,0);
    assert(!from_source(ram,sp,packet,true,false,&check).count && check==SourceCheck::material);
    put(0xadec40,std::uint32_t(tex));
    State s{}; s.prim=0x156; s.prmodecont=1; s.texa=55;
    s.ctx[0].tex0=tex; s.ctx[0].tex1=32; s.ctx[0].alpha=0x44; s.ctx[0].test=0x30000;
    s.colclamp=1; s.ctx[0].zbuf=1ull<<32;
    s.ctx[0].frame=0x010a008c; s.ctx[0].scissor=(447ull<<48)|(639ull<<16);
    s.ctx[0].xyoffset=p.x|(std::uint64_t(p.y)<<32);
    assert(prepare_title(s,p));
    Vertex v[2]{};
    v[0].x=p.x; v[1].x=p.x+640*16; v[0].y=p.y; v[1].y=p.y+32*16;
    v[0].u=v[0].v=8; v[1].u=640*16+8; v[1].v=520;
    const auto submit=[&](unsigned rgba){
        for(auto &c:v){c.r=rgba; c.g=rgba>>8; c.b=rgba>>16; c.a=rgba>>24;}
        return draw_title_sprite(s,v,2);
    };
    assert(!submit(p.layers[1].rgba)); // wrong source order refuses
    assert(submit(p.layers[0].rgba) && submit(p.layers[1].rgba));
    assert(!submit(p.layers[1].rgba) && emissions==2);
    assert(draws[0].image->blocks[0]==9 && draws[1].image->blocks[0]==17 && draws[1].image->blocks.back()==31u<<16);
    assert(draws[0].v[1].y==p.y+448*16 && draws[1].v[1].v==448*16+8 && draws[1].v[1].a==64);
    assert(draws[1].s.ctx[0].frame==s.ctx[0].frame && draws[1].s.ctx[0].alpha==s.ctx[0].alpha && draws[1].s.texa==s.texa);
    assert(draws[0].coat && draws[1].coat && draws[0].coat->coat.rgba==p.layers[0].rgba &&
           draws[1].coat->coat.rgba==p.layers[1].rgba && draws[1].coat->linear);
    assert(draws[0].coat->pixels.data.get()==draws[0].image->blocks.data() &&
           draws[1].coat->pixels.data.get()==draws[1].image->blocks.data());
    auto one=p; one.count=1; one.layers[0]={p.layers[1].rgb,0x80604020};
    assert(prepare_title(s,one) && submit(one.layers[0].rgba));
    assert(draws[2].image==draws[1].image); // tint/alpha did not replace pixels
    ram[front+rgb_bytes-1]=37;
    assert(prepare_title(s,one) && submit(one.layers[0].rgba));
    assert(draws[3].image!=draws[2].image && draws[3].image->blocks.back()==37u<<16);
    put(sp-8,0x134804);
    put(packet+32,1);
    put(0xc3ee28,128);
    assert(!from_source(ram,sp-16,packet,false,true,&check).count && check==SourceCheck::nonneutral);
    const auto tinted=from_source(ram,sp,packet,false,false,&check);
    assert(check==SourceCheck::ready && tinted.count==1 && tinted.layers[0].rgba==0x80604020);
    put(0xc3ee30,0x808080);
    const auto direct=from_source(ram,sp-16,packet,false,true,&check);
    assert(check==SourceCheck::ready);
    assert(direct.count==1 && direct.direct && direct.frame_page==140 && direct.layers[0].rgb.data()==ram.data()+front);
    one.direct=true; one.frame_page=140;
    assert(prepare_title(s,one));
    const auto &copy=draws.back();
    assert(copy.s.ctx[0].frame==0x010a008c && copy.s.prim==0x116 && copy.v[0].u==0 && copy.v[1].v==448*16);
    assert(copy.image==draws[3].image && emissions==5);
    assert(!copy.coat && !draws[2].coat);
    // The canonical two title kicks survive a qualification refusal intact.
    const auto depth=s.ctx[0].zbuf;
    s.ctx[0].test=0x50000;
    assert(prepare_title(s,p) && submit(p.layers[0].rgba) && submit(p.layers[1].rgba));
    assert(emissions==7 && !draws[5].coat && !draws[6].coat && s.ctx[0].zbuf==depth);
    s.ctx[0].test=0x30000; ++s.ctx[0].xyoffset;
    assert(prepare_title(s,p) && submit(p.layers[0].rgba) && submit(p.layers[1].rgba));
    assert(emissions==9 && !draws[7].coat && !draws[8].coat);
}
}
int main(){ps2::gs::gpu::run();}
''')
    cpp = tmp_path / 'title.cpp'
    cpp.write_text(test)
    inc = ROOT / 'upstream/runtime/runtime/include'
    sdk = ROOT / 'tests/vendor/wgpu-native/include'
    engine = ROOT / 'upstream/runtime/engine/include'
    binary = tmp_path / 'title'
    subprocess.run([os.environ.get('CXX', 'g++'), '-std=c++20', '-O1', '-I'+str(inc), '-I'+str(sdk),
                    '-I'+str(gpu), '-I'+str(engine), '-I'+str(ROOT/'native'), str(cpp), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)


def test_title_aot_gif_commit_and_fallback(tmp_path, elf):
    name = os.environ.get('AT1_TITLE_AOT') or os.environ.get('AT1_GENERATED')
    if not name:
        pytest.skip('set AT1_TITLE_AOT to the pinned pre-menu AOT')
    assert name
    raw = (Path(name) / 'unit_000D.cpp').read_text()
    title = menu.bind_whole_backdrop(menu.bind_title_backdrop(menu.transform_unit('unit_000D.cpp', raw)))
    title = menu.bind_new_game_transition('unit_000D.cpp', title)
    for pc in (0x1345e8, 0x1348a4):
        hook = f'    ps2::at1_desktop_pointer::session().menu_keyboard_observe(c, 0x{pc:08X}u, std::span<const std::uint8_t>(ps2::PS2_RAM, ps2::kRamSize));\n'
        assert title.count(hook) == 1
        title = title.replace(hook, '')  # keyboard owner is outside this graphics witness
    units = {'000D': title}
    for unit, digest in {
        '0001': '06abfed48c662a9581a01357bb1438de9cd09e7cd3c10ece8559f9b9ef123883',
        '0003': '388d3bed0cf590d7bade1a6025fd7628878939064b85e02234017ca4eda6548b',
        '0004': 'a599c27afd01a5eabc99716e2e11cf49e3d927c10f35266489c8acfcec498909',
    }.items():
        data = (Path(name) / f'unit_{unit}.cpp').read_bytes()
        assert menu.sha(data) == digest
        units[unit] = data.decode()

    def slice_(source, begin, end):
        return source[source.index(f'\nL_{begin}:\n') + 1:source.index(f'\nL_{end}:\n')]

    funcs = []
    for unit, spans, entries, other in (
        ('000D', [('00134590', '001348D0'), ('00134C34', '00134CD0'), ('00134DE8', '0013520C')],
         ['00134590', '001345E8', '00134C34', '00134DE8', '00135040', '00135098', '001350D4', '001350EC',
          '00135120', '00135158', '00135184', '001351AC'], ''),
        ('0001', [('0010694C', '00106A0C')], ['0010694C'], ''),
        ('0003', [('0010DE48', '0010DED4'), ('0010DF5C', '0010E02C')], ['0010DE48', '0010DF5C'],
         'case 175: case 245: case 249: c.pc=c.r[31].w[0]; return;'),
        ('0004', [('00111844', '001119F0')], ['00111844'], ''),
    ):
        source = units[unit]
        body = '\nstd::abort();\n'.join(slice_(source, a, b) for a, b in spans)
        cases = ' '.join(re.findall(rf'^    case \d+u: goto L_{pc};$', source, re.M)[0] for pc in entries)
        funcs.append(f'void unit_{unit}(Cpu &c, unsigned entry, unsigned depth) {{\n'
                     f'switch(entry) {{ {cases} {other} default: std::abort(); }}\n{body}\nstd::abort();\n}}')
    (tmp_path / 'title_aot.inc').write_text('\n'.join(funcs))
    sdk = (Path(name) / 'unit_008F.cpp').read_bytes()
    assert menu.sha(sdk) == '52d759c7dbeb77d99a95ad003109abb681addca819c889e8a5f6b2cea12a9c53'
    source = sdk.decode()
    spans = (('0033FA78', '0033FAB0'), ('0033F350', '0033F3C0'),
             ('0033F448', '0033F470'), ('0033F7D8', '0033F840'))
    cases = ' '.join(re.findall(rf'^    case \d+u: goto L_{a};$', source, re.M)[0] for a, _ in spans)
    (tmp_path / 'title_sdk_dma.inc').write_text(f'switch(entry) {{ {cases} default: std::abort(); }}\n'
        + '\n'.join(slice_(source, a, b) + '\nstd::abort();\n' for a, b in spans))

    desc = []
    for row in retail.descriptors(elf)[0]:
        d = int(row['descriptor'], 16)
        for off, key in [(16, 'uv0_12_4'), (32, 'xy0_12_4'), (48, 'uv1_12_4'), (64, 'xy1_12_4')]:
            for i, v in enumerate(row[key]):
                desc.append(f'st32({d+off+i*4}, {int(v)}u);')
        desc.append(f'st32({d+80}, 1u);')
    (tmp_path / 'title_desc.inc').write_text('\n'.join(desc))
    tpl = tmp_path / 'title_templates.bin'
    tpl.write_bytes(b''.join(elf.read(addr, 16) for addr in (0x94b2e0, 0x94b300, 0x94b530)))
    rt = ROOT / 'upstream/runtime/runtime'
    exe = tmp_path / 'title-aot-gif'
    compiler = shlex.split(os.environ.get('AT1_TITLE_CXX') or os.environ.get('CXX') or 'clang++')
    subprocess.run([*compiler, '-std=c++20', '-O1', '-DPS2_GPU',
                    '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                    *['-I'+str(p) for p in (tmp_path, rt/'src', rt/'include', ROOT/'native', rt.parent/'engine/include')],
                    str(ROOT / 'tests/title_backdrop_aot.cpp'), str(rt/'src/gs/gif.cpp'), str(rt/'src/dmac.cpp'), '-o', str(exe)],
                   check=True, timeout=120)
    subprocess.run([str(exe), str(tpl)], check=True, timeout=30)
