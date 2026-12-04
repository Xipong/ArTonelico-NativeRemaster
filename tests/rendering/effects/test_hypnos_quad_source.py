"""Independent retail disk_5 source quad, then its native offscreen consumer.

This binds a resident battle object and its retail image, NOT the bright orb at
source 30380. The retained draw-path trace for that source is missing. The
fixture enters the candidate explicitly with a controlled camera. No GIF packet,
VRAM upload or GS decode is run. Only the original pre-write projection runs
as an independent coordinate oracle.
"""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from hashlib import sha256
import os
import struct
import subprocess

import pytest

from rendering.effects.test_effect_hse_source import capture
from test_native_battle_pointer import HARNESS

ROOT = Path(__file__).resolve().parents[3]
RUNTIME = ROOT / 'upstream/runtime/runtime/include'
ENGINE = ROOT / 'upstream/runtime/engine'
OBJECT = 0xD0AD50


@pytest.mark.parametrize('offscreen', [False, True], ids=['source', 'native-vulkan'])
def test_hypnos_disk_quad_source(tmp_path, offscreen):
    data_path, retained_path, generated_path = (os.environ.get(k, '') for k in (
        'AT1_EFFECT_DATA', 'AT1_RETAINED_RUNS', 'AT1_SYSTEM_MENU_GENERATED'))
    if not all((data_path, retained_path, generated_path)):
        pytest.skip('requires installed retail data, retained battle state and pinned AOT')
    sdk_path = os.environ.get('AT1_LINUX_VULKAN_ROOT')
    if offscreen and not sdk_path:
        pytest.skip('requires the pinned Linux Vulkan SDK for Vulkan readback')
    sys.path.insert(0, str(ROOT / 'tools'))
    import artonelico_resources as ar
    from install_rpk_assets import ARCHIVE_BYTES
    from asset_registry import fp_tables
    from at1_tim2 import inspect_tim2
    from compare_battle_typography import decode_linear_indexed
    from native_state_layout import read_layout
    from resource_profile import load_profile, validate_elf

    data, retained, generated = map(Path, (data_path, retained_path, generated_path))
    elf = (data / 'boot.elf').read_bytes()
    profile = load_profile()
    image = validate_elf(elf, profile)
    assert struct.unpack_from('<3I', elf, image.offset(0x4374A8, 12)) == (253, 0x636301, 0x94DA90)
    assert image.cstring(0x94DA90, 64) == b'res/TIM/effect/disk_5.tm2\0'
    pack_path = data / 'assets/rpk/fpack/effect.fp'
    roots = ar.read_elf_index(elf, ARCHIVE_BYTES)
    ordinal, pack, _, _, members = next(row for row in fp_tables(elf, roots, profile)
                                        if row[1].name == 'fpack/effect.fp')
    disk = members[9]
    assert ordinal == 2490 and disk.name == 'res/TIM/effect/disk_5.tm2.lzr'
    with pack_path.open('rb') as f:
        f.seek(disk.offset)
        tim = ar.decompress_lzr(f.read(disk.size), maximum_size=1 << 20)
    assert sha256(tim).hexdigest() == 'a5c59b65c6b9998223c6e07b623f8a7e1e7095d8b720049cacdc95fcc12c0759'
    pic, = inspect_tim2(tim)['pictures']
    assert tuple(pic[k] for k in ('width', 'height', 'image_type', 'clut_type', 'clut_colors')) == (128, 128, 5, 3, 256)
    assert int(pic['tex1'], 16) & 0x1e0 == 0x60  # linear min/mag, no mip selection
    texture = tmp_path / 'disk_5.tm2'
    texture.write_bytes(tim)
    expected, w, h = decode_linear_indexed(tim)
    assert (w, h) == (128, 128)
    expected = bytearray(expected)
    expected[3::4] = bytes((a * 255 + 64) // 128 for a in expected[3::4])
    reference = tmp_path / 'disk_5.rgba'
    reference.write_bytes(expected)

    with capture(retained, 'at-v16e-controller-attack-8910e5584a964bd8a9132d66745ba27b',
                 'controller-evidence.zip', 'f985b103364c3d4f924e85b0b7ace327a9cf41d7a46d17f8171974457e1b6637') as z:
        state, = [n for n in z.namelist() if n.endswith('f028000/report.state')]
        with z.open(state) as f:
            layout = read_layout(f)
            assert layout.frame == 28000
            f.seek(layout.ram_offset + OBJECT)
            obj = f.read(0x640)
            assert len(obj) == 0x640
            f.seek(layout.ram_offset + 0xAF2720 + 40)
            name = b'res/TIM/effect/disk_5.tm2\0'
            assert f.read(len(name)) == name
    assert struct.unpack_from('<I', obj, 0x600) == (253,)
    assert struct.unpack_from('<h', obj, 0x62C) == (-1,)  # resident, not an active invocation
    (tmp_path / 'actor.bin').write_bytes(obj)

    def span(name, digest, lo, hi):
        raw = (generated / name).read_bytes()
        assert sha256(raw).hexdigest() == digest
        text = raw.decode('ascii')
        begin, end = (f'\nL_{pc:08X}:\n' for pc in (lo, hi))
        assert text.count(begin) == text.count(end) == 1
        return text[text.index(begin):text.index(end)]

    helper = span('unit_0090.cpp', 'e8b4bb0aba3a9eb45fb597e37ed6b7d7a4d648de078ca522cb6974a094a3416f',
                  0x341F68, 0x341F90)
    quad = span('unit_0030.cpp', 'd909a16d6d746e0607a147eafe6e500b26e5c39a72938d0ff12cd48b44f81441',
                0x1C2210, 0x1C2428)
    project = span('unit_0016.cpp', '6eee63d10c1166845049a93a5105f2ebc3b9572163a8fded4add17bebfe8e9af',
                   0x15873C, 0x15884C)
    prefix = HARNESS[:HARNESS.index('namespace bp=')]
    source = tmp_path / 'quad.cpp'
    source.write_text(prefix + r'''
#include <cassert>
#include <iterator>
#include "at1/textured_effect_source.hpp"
namespace author=at1::effect_author;
namespace source=at1::textured_effect_source;
namespace ps2 {
constexpr unsigned actor=0xd0ad50, context=0xc00000, sentinel=0xfeed00;
static author::Image image;
static std::vector<author::Group> captured;
static void unit_0016(Cpu &, unsigned, unsigned);
static void unit_0015(Cpu &c,unsigned entry,unsigned) {
    assert(entry==172 && c.r[31].w[0]==0x1c2410);
    assert(c.r[4].w[0]==context && c.r[5].w[0]==actor+0x570);
    const unsigned q=c.r[5].w[0];
    const float half=std::bit_cast<float>(ld32(actor+0x18))-5.f;
    for(unsigned i=0;i<4;++i) {
        assert(ld32(q+0x50+16*i)==std::bit_cast<unsigned>(i&1?half:-half));
        assert(ld32(q+0x54+16*i)==0);
        assert(ld32(q+0x58+16*i)==std::bit_cast<unsigned>(i&2?half:-half));
        assert(ld32(q+0x5c+16*i)==0x3f800000);
    }
    assert(ld32(q+0x90)==253 && ld32(q+0x94)==0);
    assert(ld32(context+0x484)==0);
    std::array<source::Corner,4> corners;
    source::Matrix columns;
    std::array<std::uint8_t,4> rgba;
    const auto real=[](unsigned addr) { return std::bit_cast<float>(ld32(addr)); };
    for (unsigned i=0;i<4;++i) {
        for (unsigned j=0;j<4;++j) {
            corners[i].position[j]=real(q+0x50+16*i+4*j);
            columns[i][j]=std::bit_cast<float>(c.vu0.vf[20+i].w[j]);
        }
        corners[i].s=real(q+0x10+16*i);
        corners[i].t=real(q+0x14+16*i);
        rgba[i]=ld32(q+4*i);
    }
    assert((rgba==std::array<std::uint8_t,4>{0,0,0,96}));
    assert(corners[0].s==.5f && corners[3].s==1.f && corners[0].t==0 && corners[3].t==.5f);
    assert(image.ordinal==ld32(q+0x90));
    const auto draw=source::make_quad(0,image,corners,columns,rgba,author::Material::Blend::source_over);
    assert(draw);
    auto malformed=corners;
    malformed[0].s=2.f;
    assert(!source::make_quad(0,image,malformed,columns,rgba,draw->material.blend));
    auto unsupported=columns;
    unsupported[0][3]=.032f;
    unsupported[3][3]=4.f;
    assert(!source::make_quad(0,image,corners,unsupported,rgba,draw->material.blend));
    // Advance only the actual AOT projection, with a private result buffer.
    // Never enter its GIF writer or read back a constructed packet.
    auto oracle=c;
    oracle.budget=10000;
    constexpr auto result=context+0x1000;
    set32(oracle.r[4],result); set32(oracle.r[5],q+0x50); set32(oracle.r[6],4);
    set32(oracle.r[31],sentinel);
    unit_0016(oracle,25,0);
    assert(oracle.pc==sentinel && oracle.r[2].w[0]==0);
    for (unsigned i=0;i<4;++i) {
        const auto &v=draw->vertices[i];
        assert(v.x16==int(ld32(result+16*i)) && v.y16==int(ld32(result+16*i+4)) && v.z==int(ld32(result+16*i+8)));
        assert(ld32(result+16*i+12)==1);
    }
    captured.push_back({{{{1728*16,1824*16,640,448}}},{image},{*draw}});
    c.pc=c.r[31].w[0]; // no GIF work
}
''' + 'void unit_0090(Cpu& c,unsigned entry,unsigned) {assert(entry==165);'+helper+'}\n'
        + 'void unit_0030(Cpu& c,unsigned,unsigned depth) {'+quad+'}\n'
        + 'static void unit_0016(Cpu& c,unsigned entry,unsigned) {assert(entry==25);'+project+'}\n}\n' + r'''
#ifdef AT1_QUAD_VULKAN
#include "hypnos_quad_vulkan.inc"
#endif
int main(int argc,char **argv){
    assert(argc==5);
    std::ifstream elf(argv[1],std::ios::binary), state(argv[2],std::ios::binary);
    std::ifstream texture(argv[3],std::ios::binary), expected(argv[4],std::ios::binary);
    const std::vector<std::uint8_t> tim2{std::istreambuf_iterator<char>(texture),{}};
    const std::vector<std::uint8_t> rgba{std::istreambuf_iterator<char>(expected),{}};
    assert(tim2.size()==17472 && !at1::hse_source::tim8(tim2));
    auto decoded=source::decode_tim2(tim2);
    assert(decoded && decoded->width==128 && decoded->height==128);
    assert(rgba.size()==decoded->pixels.size()*4 && std::memcmp(decoded->pixels.data(),rgba.data(),rgba.size())==0);
    assert(!source::decode_tim2(std::span(tim2).first(tim2.size()-1)));
    auto malformed=tim2;
    malformed[35]=3;
    assert(!source::decode_tim2(malformed));
    image={253,std::make_shared<const author::RgbaImage>(std::move(*decoded)),1,true};
    elf.seekg(0x1000); assert(elf.read(reinterpret_cast<char*>(g_ram+0x100000),9938616));
    assert(state.read(reinterpret_cast<char*>(g_ram+actor),0x640));
    // A controlled slanted camera, not one inferred from captured pixels.
    source::Matrix view{{{2.5f,.375f,.03125f,0},{0,0,0,0},{-.75f,2,.0625f,0},{2048,2048,300,1}}};
    const float center_x=std::bit_cast<float>(ld32(actor+0x60))+20;
    const float center_z=std::bit_cast<float>(ld32(actor+0x68))-20;
    for (unsigned j=0;j<4;++j) view[3][j]-=view[0][j]*center_x+view[2][j]*center_z;
    for (unsigned i=0;i<4;++i)
        for (unsigned j=0;j<4;++j) st32(context+0x50+16*i+4*j,std::bit_cast<unsigned>(view[i][j]));
    for(const float delta:{0.f,16.f}) {
        auto scale=std::bit_cast<float>(ld32(actor+0x628))+delta;
        st32(actor+0x18,std::bit_cast<unsigned>(scale));
        Cpu c{};
        c.vu0.vf[0].f[3]=1.f;
        for(unsigned j=0;j<4;++j) st32(context+0x90+20*j,0x3f800000);
        set32(c.r[4],context); set32(c.r[5],actor);
        set32(c.r[29],0x1fe5800); set32(c.r[31],sentinel);
        unit_0030(c,0,0);
        assert(c.pc==sentinel && c.r[29].w[0]==0x1fe5800);
    }
    assert(captured.size()==2);
#ifdef AT1_QUAD_VULKAN
    draw_offscreen(captured,rgba);
#endif
}
''', encoding='ascii')
    binary = tmp_path / 'quad'
    extra = []
    env = dict(os.environ)
    if offscreen:
        assert sdk_path
        sdk = Path(sdk_path)
        library = (sdk / 'lib/libat1_vulkan.so').resolve(strict=True)
        env.update(XDG_RUNTIME_DIR=str(tmp_path), XDG_CACHE_HOME=str(tmp_path / 'cache'))
        extra = ['-DAT1_QUAD_VULKAN', '-I', sdk / 'include', '-I', ROOT / 'tests',
                 *(ENGINE / f for f in ('vulkan_effect.cpp', 'scene_renderer.cpp', 'vulkan_scene.cpp', 'material_pipeline.cpp', 'texture_resource_manager.cpp', 'hse_geometry.cpp')),
                 library, f'-Wl,-rpath,{library.parent}', '-pthread']
        env['ASAN_OPTIONS'] = 'detect_leaks=0'  # native Vulkan driver's process caches
    subprocess.run([os.environ.get('AT1_EFFECT_TRACE_CXX', 'clang++'), '-std=c++20', '-O1',
                    '-ffp-contract=off', '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-I', RUNTIME, '-I', ENGINE / 'include',
                    source, *extra, '-o', binary], check=True, timeout=60)
    subprocess.run([binary, data / 'boot.elf', tmp_path / 'actor.bin', texture, reference],
                   check=True, timeout=30, env=env)
