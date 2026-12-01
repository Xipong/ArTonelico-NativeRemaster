// Production material ownership after a complete source-authored number group.
#include "render/renderer.hpp"
#include "at1_battle_numbers.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <random>
#include <stdexcept>

namespace ps2::renderer {
State g_state{};
std::uint64_t g_primitives{};
std::uint32_t g_setup_generation{};
std::vector<scene_source::PaletteSource> selected;
void load_world_palette(std::uint64_t,const scene_source::PaletteSource &source) {
    if(source)selected.push_back(source);
}
#include "number_material.inc"
}

int main() try {
    using namespace ps2::renderer;
    namespace n=at1::battle_numbers;
    unsigned checks=0;
    const auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("number material check "+std::to_string(checks));};
    std::mt19937 random(1163);
    for (unsigned test=0;test<1024;++test) {
        const unsigned alpha=(test&2)?96:128;
        State initial{};
        initial.ctx[0].native_color=301;initial.ctx[0].native_depth=501;
        initial.ctx[0].native_width=640;initial.ctx[0].native_height=448;
        initial.ctx[0].test=random();initial.ctx[0].scissor=(639ull<<16)|(447ull<<48);
        initial.ctx[0].clamp=5;initial.ctx[0].alpha=0x8000000044ull;
        initial.ctx[1].native_color=302;initial.ctx[1].native_depth=502;
        initial.ctx[1].tex0=27;initial.ctx[1].alpha=43;initial.fogcol=random();
        n::Draw draw;
        draw.texture={0,{0xc800000000000101ull,0,0},{{0xc800000000000101ull,1,1},0,256}};
        draw.run_count=test%2?2:3;
        unsigned primitives=0;
        for (unsigned run=0;run<draw.run_count;++run) {
            auto &r=draw.runs[run];r.numeric=draw.run_count==2?run==1:run!=1;
            r.count=r.numeric?1+random()%6:1;
            r.tex0=(std::uint64_t(random())<<32|random());
            const auto rgba=(alpha<<24)|(random()&0xffffffu);
            r.rgbaq=r.numeric?std::uint64_t(std::int64_t(std::int32_t(rgba))):std::uint64_t(random())<<32|rgba;
            for(unsigned j=0;j<r.count;++j) {
                auto &sprite=r.sprites[j];
                sprite.uv0=random()&0x3fff3fffu;sprite.uv1=random()&0x3fff3fffu;
                sprite.xyz0=std::uint64_t(random())<<32|random();sprite.xyz1=std::uint64_t(random())<<32|random();
            }
            primitives+=r.count;
        }
        g_state=initial;g_primitives=27;g_world_material_bindings={};selected.clear();
        retire_battle_numbers(draw);
        const auto &last=draw.runs[draw.run_count-1];
        check(g_state.ctx[0].tex0==(last.tex0&ps2::scene_source::material_texture_fields) && g_state.ctx[0].alpha==0x44);
        check(g_state.ctx[0].test==initial.ctx[0].test && g_state.ctx[0].scissor==initial.ctx[0].scissor);
        check(g_state.ctx[0].native_color==301 && g_state.ctx[0].native_depth==501);
        check(g_state.ctx[0].clamp==5 && g_state.fogcol==initial.fogcol);
        check(!std::memcmp(&g_state.ctx[1],&initial.ctx[1],sizeof(Context)));
        check(g_primitives==27+primitives && selected.size()==draw.run_count);
        check(g_world_material_bindings[0].image==draw.texture.image &&
              g_world_material_bindings[0].palette==draw.texture.palette);
        check(std::ranges::all_of(selected,[&](const auto &source){return source==draw.texture.palette;}));
        // A later source draw with no material update inherits these exact
        // values; an explicit texture replacement retires the prior owner.
        ps2::scene_source::WorldMaterial next;
        next.values.contexts[0].fields=ps2::scene_source::WorldMaterialContext::texture;
        next.values.contexts[0].texture_value=1ull<<20;next.values.contexts[0].texture_mask=ps2::scene_source::material_texture_fields;next.values.contexts[0].replaces_image=true;
        next.image_source={0xc800000000000102ull,0,0};
        apply_world_material(next);
        check(g_state.ctx[0].tex0==(1ull<<20) && g_state.ctx[0].alpha==0x44);
        check(g_world_material_bindings[0].image==next.image_source && !g_world_material_bindings[0].palette);
    }
    std::cout<<"{\"checks\":"<<checks<<",\"cases\":1024,\"opaque_cases\":512,\"faded_cases\":512,\"game_launched\":false}\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
