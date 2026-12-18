// Production material ownership after a complete source-authored number group.
#include "render/renderer.hpp"
#include "render/queue.hpp"
#include "at1_battle_numbers.hpp"
#include "at1_geometry.hpp"
#include "at1_hud_source.hpp"
#include <random>
#include <stdexcept>

namespace ps2::renderer::gpu {
extern unsigned source_palettes;
extern bool allow_palette;
extern scene_source::PaletteSource selected;
}

void check_battle_number_materials() {
    ps2::Cpu cpu{};
    using namespace ps2::renderer;
    namespace n=at1::battle_numbers;
    unsigned checks=0;
    const auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("number material check "+std::to_string(checks));};
    auto &ring=queue::render();
    const auto submit=n::submitter.load();
    check(submit!=nullptr);
    const auto consume=[&] {
        ring.flush();
        check(render_pending(false,{},1000)==ps2::Rendered::idle);
        check(ring.empty());
    };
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
        draw.texture.tex0=std::uint64_t(random())<<32|random();
        draw.tint=(alpha<<24)|(random()&0xffffffu);
        draw.row.current.number=*n::format(int(random()%10000));
        if(test%2) draw.row.kind=n::Kind::burst;
        else draw.row.maximum.number=*n::format(int(random()%10000));
        if (!test) {
            queue::role()=queue::Role::Emulation;
            check(!submit(draw)); // No direct rendering before the queue starts.
            ring.start(8);
            queue::role()=queue::Role::Render;
            check(!submit(draw) && ring.empty());
        }
        g_state=initial;
        const auto before=ps2::primitives_drawn();
        const auto palettes=gpu::source_palettes;
        queue::role()=queue::Role::Emulation;
        check(submit(draw));
        check(g_state.ctx[0].tex0==initial.ctx[0].tex0 && gpu::source_palettes==palettes);
        check(ps2::primitives_drawn()==before);
        consume();
        check(g_state.ctx[0].tex0==(draw.texture.tex0&ps2::scene_source::material_texture_fields) && g_state.ctx[0].alpha==0x44);
        check(g_state.ctx[0].test==initial.ctx[0].test && g_state.ctx[0].scissor==initial.ctx[0].scissor);
        check(g_state.ctx[0].native_color==301 && g_state.ctx[0].native_depth==501);
        check(g_state.ctx[0].clamp==5 && g_state.fogcol==initial.fogcol);
        check(g_state.ctx[1].tex0==initial.ctx[1].tex0 && g_state.ctx[1].alpha==initial.ctx[1].alpha &&
              g_state.ctx[1].native_color==302 && g_state.ctx[1].native_depth==502);
        check(ps2::primitives_drawn()==before+draw.row.glyphs() && gpu::source_palettes==palettes+1);
        check(source_texture(0).image==draw.texture.image &&
              source_texture(0).palette==draw.texture.palette);
        check(gpu::selected==draw.texture.palette);
        // A later source draw with no material update inherits these exact
        // values; an explicit texture replacement retires the prior owner.
        ps2::scene_source::WorldMaterial next;
        next.values.contexts[0].fields=ps2::scene_source::WorldMaterialContext::texture;
        next.values.contexts[0].texture_value=1ull<<20;next.values.contexts[0].texture_mask=ps2::scene_source::material_texture_fields;next.values.contexts[0].replaces_image=true;
        next.image_source={0xc800000000000102ull,0,0};
        queue::role()=queue::Role::Emulation;
        check(ps2::at1_geometry::world_material.load()(cpu,0,next));
        check(source_texture(0).image==draw.texture.image);
        consume();
        check(g_state.ctx[0].tex0==(1ull<<20) && g_state.ctx[0].alpha==0x44);
        check(source_texture(0).image==next.image_source && !source_texture(0).palette);

        if (test==1023) {
            // A missing palette is a synchronous consumer error. Keep it
            // last, because a failed FIFO marker must not be replayed.
            const auto prior=ps2::primitives_drawn();
            queue::role()=queue::Role::Emulation;
            const auto prior_palettes=gpu::source_palettes;
            gpu::allow_palette=false;
            check(submit(draw));
            ring.flush();
            bool rejected=false;
            try { render_pending(false,{},1000); }
            catch (const std::logic_error &) { rejected=true; }
            gpu::allow_palette=true;
            check(rejected && ps2::primitives_drawn()==prior);
            check(gpu::source_palettes==prior_palettes+1 && gpu::selected==draw.texture.palette);
        }
    }
}
