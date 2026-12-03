"""Native authored sprite sampling and exact material footprints."""
from pathlib import Path
import os
import subprocess

ROOT = Path(__file__).resolve().parents[1]
GPU = ROOT / 'upstream/runtime/runtime/src/render/gpu'


def test_authored_unit_sprite_texel_centers(tmp_path):
    code = r'''
#include "sprite_texture_bounds.hpp"
#include <cassert>
#include <iostream>
int main(){
 unsigned checks=0;const auto ck=[&](bool b){assert(b);++checks;};
 std::array<unsigned,40>s{};std::array<unsigned,28>r{};std::array<unsigned,2>bounds{};
 s[0]=2|16;s[14]=1;s[15]=10|(5u<<8);r[1]=1;
 const auto put=[&](unsigned at,float value){r[at]=std::bit_cast<unsigned>(value);};
 const auto title=[&]{r={};r[1]=1;put(6,640);put(7,32);put(15,8);put(16,8);put(18,10248);put(19,520);};
 title();ck(native_sprite_sampling::unit_texel_centers(s.data(),r.data(),bounds));
 ck(bounds[0]==(639u<<16)&&bounds[1]==(31u<<16));
 // All integer translations and both geometry/UV directions keep exactly
 // the same original texel footprint. Single-cell sprites are included.
 for(unsigned format:{0u,1u})for(unsigned filter:{0u,16384u})for(unsigned wrap:{0u,1u,2u})
 for(int x:{-32,0,7,640})for(int y:{-16,0,32,416})for(int size:{1,8,32})
 for(bool reverse_xy:{false,true})for(bool flip_uv:{false,true}){
  title();s[0]=2|16|filter;s[14]=format;s[7]=(wrap<<24)|(wrap<<26);s[18]=639u<<16;s[19]=31u<<16;
  const float a=reverse_xy?float(size):0.f,b=reverse_xy?0.f:float(size);
  put(4,x+a);put(5,y+a);put(6,b-a);put(7,b-a);
  const auto uv=[&](float position){return (flip_uv?size-.5f-position:position+.5f)*16;};
  put(15,uv(a));put(16,uv(a));put(18,uv(b));put(19,uv(b));
  ck(native_sprite_sampling::unit_texel_centers(s.data(),r.data(),bounds));
  ck(bounds[0]==(unsigned(size-1)<<16)&&bounds[1]==(unsigned(size-1)<<16));
 }
 s={};s[0]=2|16;s[14]=1;s[15]=10|(5u<<8);title();
 const auto refused=[&]{bounds={0xdeadbeef,0xcafebabe};ck(!native_sprite_sampling::unit_texel_centers(s.data(),r.data(),bounds));ck(bounds[0]==0xdeadbeef&&bounds[1]==0xcafebabe);};
 for(unsigned flag:{0x200u,0x400u}){r[1]|=flag;refused();r[1]&=~flag;}
 for(unsigned kind:{0u,2u,3u}){r[1]=kind;refused();}r[1]=1;
 put(4,.25f);refused();title();put(6,639);refused();title();put(18,10247);refused();title();
 put(15,0);put(18,10240);refused();title(); // no authored half-texel convention
 put(7,0);refused();title();put(7,std::numeric_limits<float>::infinity());refused();title();
 s[0]&=~16u;refused();s[0]|=16u;s[14]=2;refused();s[14]=1;
 s[7]=3u<<26;refused();s[7]=2u<<26;s[19]=1|(31u<<16);refused();s[19]=30u<<16;refused();
 s[7]=0;s[15]=10|(4u<<8);refused();s[15]=12|(5u<<8);refused();
 std::cout<<"static sprite checks="<<checks<<"\n";
}
'''
    cpp, exe = tmp_path / 'static-sprite.cpp', tmp_path / 'static-sprite'
    cpp.write_text('#include <limits>\n' + code)
    subprocess.run(['g++', '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-I' + str(GPU), str(cpp), '-o', str(exe)], check=True, timeout=90)
    subprocess.run([str(exe)], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))


def test_material_footprint_charts(tmp_path):
    cpp, exe = tmp_path / 'material-footprint.cpp', tmp_path / 'material-footprint'
    cpp.write_text(r'''
#include "sprite_texture_bounds.hpp"
#include <cassert>
int main() {
    using namespace native_sprite_sampling;
    std::array<unsigned,53> setup{};
    // Equal endpoints do not imply equal coverage: the authored cell chart
    // covers four point taps, while a continuous rectangle reaches a fifth.
    assert(point_span(7,4,8,72)==(3u<<16));
    assert(point_span(11,-4,72,8)==(3u<<16));
    assert(continuous_span(.5f,4.5f)==(4u<<16));
    assert(continuous_span(4.5f,.5f)==(4u<<16));
    const std::array<unsigned,2> bounds{3u<<16,5u<<16};
    Footprint{bounds,Chart::point_samples}.apply(setup.data());
    assert(setup[41]==4 && setup[42]==bounds[0] && setup[43]==bounds[1]);
    Footprint{bounds,Chart::linear_centers}.apply(setup.data());
    assert(setup[41]==32 && setup[42]==bounds[0] && setup[43]==bounds[1]);
    setup[50]=1;
    Footprint{bounds,Chart::source_cells,{-7,19},3,2}.apply(setup.data(),1280);
    assert(setup[41]==(4u|64u|1024u|8192u|16384u));
    assert(std::bit_cast<int>(setup[44])==-7 && setup[45]==19 && setup[46]==1280 && setup[47]==1);
    Footprint{bounds,Chart::continuous_uv}.apply(setup.data());
    assert(setup[41]==(4u|262144u));
    Footprint{bounds,Chart::replacement_samples}.apply(setup.data());
    assert(setup[41]==4 && setup[43]==bounds[0] && setup[44]==bounds[1]);
    setup={};setup[0]=2|16|16384;setup[14]=0x13;setup[15]=8|(8u<<8);
    unsigned atlas=0;
    assert(atlas_u_bounds(setup.data(),{7,5,29,41},atlas) && atlas==(7u|(29u<<16)));
    apply_atlas_u(setup.data(),atlas);
    assert(((setup[7]>>24)&3u)==2 && setup[18]==atlas);
    assert(!atlas_u_bounds(setup.data(),{6,5,29,41},atlas));
    assert(!atlas_u_bounds(setup.data(),{7,5,30,41},atlas));
    std::array<unsigned,4> taps{};
    assert((atlas_opacity_taps(setup.data(),{7.f,5.f,30.f,42.f},taps) &&
            taps==std::array<unsigned,4>{7,4,29,42}));
    assert((atlas_opacity_taps(setup.data(),{7.f,0.f,30.f,42.f},taps) &&
            taps==std::array<unsigned,4>{7,0,29,255}));
    setup[7]=3u<<24;setup[18]=7u|(240u<<16);
    assert(!atlas_u_bounds(setup.data(),{7,5,29,41},atlas));
    assert((atlas_opacity_taps(setup.data(),{7.f,5.f,30.f,42.f},taps) &&
            taps==std::array<unsigned,4>{240,4,247,42}));
    setup[52]=1;
    assert(!atlas_opacity_taps(setup.data(),{7.f,5.f,30.f,42.f},taps));
}
''')
    subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-I' + str(GPU), str(cpp), '-o', str(exe)], check=True, timeout=30)
    subprocess.run([str(exe)], check=True, timeout=5)


def test_point_cells_preserve_texels_across_materials(tmp_path):
    cpp = tmp_path / 'indexed-cells.cpp'
    exe = tmp_path / 'indexed-cells'
    cpp.write_text(r'''
#include "sprite_texture_bounds.hpp"
#include <cassert>
#include <limits>
int main() {
    std::array<unsigned,40> s{};
    std::array<unsigned,28> r{};
    std::array<unsigned,2> bounds{};
    std::array<std::int32_t,2> offset{};
    unsigned mirror=0;
    s[0]=2|8|16|32|512|2048|8192; s[3]=1; s[7]=(0x44u<<12)|(1u<<8); s[15]=8|(8u<<8);
    const auto position=[&](float x,float y,float w,float h,float u,float v) {
        r={};r[1]=1;
        const auto put=[&](unsigned i,float f){r[i]=std::bit_cast<unsigned>(f);};
        put(4,x);put(5,y);put(6,w);put(7,h);
        put(15,u*16);put(16,v*16);put(18,(u+w)*16);put(19,(v+h)*16);
    };
    const auto admit=[&]{return native_sprite_sampling::point_cells(s.data(),r.data(),bounds,offset,mirror);};
    const auto refuse=[&]{
        bounds.fill(~0u);offset.fill(1024);mirror=true;
        assert(!admit()&&bounds[0]==~0u&&bounds[1]==~0u&&offset[0]==1024&&offset[1]==1024&&mirror);
    };
    s[14]=0x13;position(41,113,192,256,.5f,.5f);
    assert(admit()&&bounds[0]==(191u<<16)&&bounds[1]==(255u<<16)&&offset[0]==-41&&offset[1]==-113);
    s[14]=0x1b;s[15]=8|(7u<<8);position(120,152,53,44,53.5f,.5f);
    assert(admit()&&bounds[0]==(53u|(105u<<16))&&bounds[1]==(43u<<16)&&offset[0]==-67&&offset[1]==-152);
    position(-12,239,46,27,108.5f,101.5f);
    assert(admit()&&!mirror&&offset[0]==120&&offset[1]==-138&&bounds[1]==(101u|(127u<<16)));
    const auto saved_r=r;const auto saved_s=s;
    for(unsigned bit:{2,16,16384}) {s[0]^=bit;refuse();s=saved_s;}
    // Independent material operations cannot move a source texel to its
    // neighbour. Cover unblended DECAL, alpha tests, masks and palette widths.
    for(unsigned bit:{4,8,32,64,128,512,1024,8192}) {
        s[0]^=bit;assert(admit()&&offset[0]==120&&offset[1]==-138);s=saved_s;
    }
    for(unsigned fmt:{0u,1u,2u,0xau,0x13u,0x14u,0x1bu,0x24u,0x2cu}) {s[14]=fmt;assert(admit());s=saved_s;}
    s[14]=0x30;refuse();s=saved_s;
    s[3]=0;assert(admit());s=saved_s;s[16]=2;assert(admit());s=saved_s;
    s[7]^=1u<<8;assert(admit());s=saved_s;s[7]^=1u<<12;assert(admit());s=saved_s;
    for(unsigned bit:{0x200u,0x400u}) {r[1]|=bit;refuse();r=saved_r;}
    position(-12.5f,239,46,27,108.5f,101.5f);refuse();
    position(-12,239,46,27,108.f,101.5f);refuse();
    position(-12,239,46,27,108.5f,102.5f);refuse();  // would wrap
    r=saved_r;r[16]=std::bit_cast<unsigned>(127.5f*16);r[19]=std::bit_cast<unsigned>(100.5f*16);
    assert(admit()&&mirror==2&&offset[0]==120&&offset[1]==366);
    r[16]=std::bit_cast<unsigned>(255.5f*16);r[19]=std::bit_cast<unsigned>(228.5f*16);
    assert(admit()&&mirror==2&&offset[1]==366); // a whole V repeat period
    position(42,77,192,102,1.5f,.5f);
    r[15]=std::bit_cast<unsigned>(192.5f*16);r[18]=std::bit_cast<unsigned>(.5f*16);
    s[14]=0x13;s[15]=8|(8u<<8);
    assert(admit()&&mirror&&bounds[0]==(1u|(192u<<16))&&offset[0]==234&&offset[1]==-77);
    r[15]=std::bit_cast<unsigned>(447.5f*16);r[18]=std::bit_cast<unsigned>(255.5f*16);
    assert(admit()&&mirror&&bounds[0]==(191u<<16)&&offset[0]==233&&offset[1]==-77);
    s[7]|=1u<<24;refuse();s[7]&=~(1u<<24); // real clamp cannot drop a repeat period
    r[15]=std::bit_cast<unsigned>(446.5f*16);r[18]=std::bit_cast<unsigned>(254.5f*16);
    refuse(); // the last covered cell really samples a different period
    r[18]=std::bit_cast<unsigned>(1023.5f*16);refuse(); // wrapped endpoint is not unit-affine
    s=saved_s;
    r=saved_r;r[7]=std::bit_cast<unsigned>(std::numeric_limits<float>::infinity());refuse();
    r=saved_r;r[18]=std::bit_cast<unsigned>(45.f*16);refuse();  // non-unit and reversed
    r=saved_r;r[18]=std::bit_cast<unsigned>(146.5f*16);refuse(); // non-unit, forward
}
''')
    subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                    '-I' + str(GPU), str(cpp), '-o', str(exe)], check=True, timeout=30)
    subprocess.run([str(exe)], check=True, timeout=5)
