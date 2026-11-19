// Production text suffix and retail-style guest chrome, without a GPU or retail assets.
#include "native_pc_window_fixture.hpp"
namespace ps2::at1_input_prompts {void accepted_input(Device){}}

namespace {
constexpr coords::DisplayMetrics display{1920,1080,1920,1080,1};
void check_chrome(const Fixture &f,unsigned slot,unsigned art) {
    const auto widget=f.widget(slot);
    const auto sprite=page::read<std::uint32_t>(widget);
    const auto original=Fixture::sprites[art];
    assert(page::read<std::uint16_t>(widget+8)==0); // visible through the guest renderer
    assert(page::read<std::uint16_t>(widget+12)==Fixture::widget_types[art]);
    assert(page::read<std::uint32_t>(widget+24)==0x80808080u+art);
    if(!f.host.widescreen) {assert(sprite==original);return;}
    assert(sprite>=f.list+page::text_lines*48+4 && sprite<f.header+page::extra_bytes);
    for(unsigned i=0;i<(art<3?9u:1u);++i) {
        const auto source=original+i*20,copy=sprite+i*20;
        // Widescreen adapts the destination width only, not textures or palette.
        assert(page::read<std::uint16_t>(copy+10)==12);
        for(unsigned byte=0;byte<20;++byte)if(byte!=10 && byte!=11)
            assert(ps2::g_ram[copy+byte]==ps2::g_ram[source+byte]);
    }
}
}

int main() {
    for(bool wide:{false,true}) {
        Fixture f(display,wide);
        const std::vector before(ps2::g_ram+f.widget(0),ps2::g_ram+f.header+page::extra_bytes);
        f.draw();
        assert(std::equal(before.begin(),before.end(),ps2::g_ram+f.widget(0)));
        assert(captured.wide_pc==wide&&captured.glyph_opacity==128);
        for(unsigned i=0;i<page::plates;++i) {
            check_chrome(f,i,0);check_chrome(f,page::bezel_slot+i,2);
            if(i && i<page::rows) {
                const auto x=page::read<std::uint16_t>(f.widget(i)+4);
                const auto previous=page::read<std::uint16_t>(f.widget(i-1)+4);
                assert(x==previous+(wide?4:6));
                assert(x==page::read<std::uint16_t>(f.widget(page::bezel_slot+i)+4));
            }
        }
        check_chrome(f,page::highlight_slot,1);
        check_chrome(f,page::arrow_slot,3);check_chrome(f,page::arrow_slot+1,4);

        // Text and the hit map travel with the original GS owner origin, not
        // with the desktop window or draft output resolution.
        const auto glyph_x=ui::target_x(captured)+captured.glyphs.front().x*(wide?.75:1.0);
        const auto glyph_y=captured.y+captured.glyphs.front().y;
        const auto p=f.collect();
        assert(!p.root&&p.owner==Fixture::owner&&p.epoch==page::view().epoch);
        f.cpu.r[18].sd[0]+=12*16;f.cpu.r[17].sd[0]+=3*16;
        f.draw();const auto moved=f.collect();
        assert(ui::target_x(captured)+captured.glyphs.front().x*(wide?.75:1.0)==glyph_x+12);
        assert(captured.y+captured.glyphs.front().y==glyph_y+3);
        for(unsigned i=0;i<page::rows;++i) {
            const auto r=p.bounds[i];assert(r[0]<r[2]&&r[1]<r[3]);
            if (wide) {
                const int left=179+page::read<std::uint16_t>(f.widget(i)+4);
                assert(r[0]==left*page::pointer_units && r[2]==(left+322)*page::pointer_units);
                const auto fallback=page::read<std::uint16_t>(f.list+(i+1)*48+4);
                const auto displayed=320+3*(179+fallback);
                assert(displayed>=4*(left+16) && displayed<4*(left+17));
            }
            assert(moved.bounds[i]==(std::array{r[0]+12*page::pointer_units,r[1]+3*page::pointer_units,
                                               r[2]+12*page::pointer_units,r[3]+3*page::pointer_units}));
        }
    }

    // Hit the original visible arrow widgets; their measured bounds must
    // match the sprite sizes, including the widescreen adaptation.
    for(unsigned i:{0u,1u}) {
        Fixture f(display,true);f.draw();const auto p=f.collect();f.present(p);
        assert(p.arrow_row==0);
        const auto widget=f.widget(page::arrow_slot+i),sprite=page::read<std::uint32_t>(widget);
        const int x=179+page::read<std::uint16_t>(widget+4),y=52+page::read<std::uint16_t>(widget+6);
        const int w=page::read<std::uint16_t>(sprite+10),h=page::read<std::uint16_t>(sprite+12);
        assert(p.arrows[i]==(std::array{x*page::pointer_units,y*page::pointer_units,
                                       (x+w)*page::pointer_units,(y+h)*page::pointer_units}));
        const auto [ax,ay]=Fixture::center(p.arrows[i]);
        assert(desktop_input::pointer_bridge().click(ps2::pc_frame,ax,ay,false).owned);
        f.update();page::HostRequest request;
        assert(page::host_take(request)&&request.command==page::Command::resolution&&request.step==(i?1:-1));
    }
    {
        Fixture f(display,true);f.draw();const auto p=f.collect();f.present(p);
        auto &bridge=desktop_input::pointer_bridge();
        const auto n=coords::source::normalized_bounds(p.bounds[0],page::pointer_units);
        const int y=(n[1]+n[3])/2;
        unsigned row=99;bool cancel=false;int step=0;
        assert(bridge.click(ps2::pc_frame,n[2],y,false).owned);
        assert(!page::pointer_take(row,cancel,&step));
        assert(bridge.click(ps2::pc_frame,n[2]-1,y,false).owned);
        assert(page::pointer_take(row,cancel,&step)&&row==0&&!cancel&&step==1);
    }
    {
        Fixture f(display,true);f.draw();const auto p=f.collect();f.present(p);
        const auto [ax,ay]=Fixture::center(p.arrows[0]);
        assert(desktop_input::pointer_bridge().click(ps2::pc_frame,ax,ay,false).owned);
        page::write<std::uint16_t>(f.widget(page::arrow_slot)+8,0xffff);
        f.update();page::HostRequest request;assert(!page::host_take(request));
    }

    // Source drift and failed font/submission leave the source fallback intact;
    // a fading glyph canvas is drawn without admitting mouse input.
    for(unsigned failure=0;failure<5;++failure) {
        Fixture f(display);
        if(failure==0)f.cpu.r[28].d[0]^=4;
        if(failure==1)accept=false;
        if(failure==2)page::write<std::uint8_t>(f.list+28,0);
        if(failure==3)font_ok=false;
        if(failure==4)page::write<std::uint8_t>(f.binding.fade,64);
        const std::vector before(ps2::g_ram+f.header,ps2::g_ram+f.header+page::extra_bytes);
        assert(page::draw_native_list(f.cpu,f.binding)==(failure==4?2:0));
        assert(std::equal(before.begin(),before.end(),ps2::g_ram+f.header));
        ++ps2::pc_frame;page::PointerSnapshot p;assert(!page::pointer_collect(ps2::pc_frame,display.revision,p));
        assert(calls==(failure==1||failure==4?1u:0u));
        if(failure==4)assert(captured.glyph_opacity==64);
    }
    std::cout<<"System PC page PASS: original chrome, glyph-only composition, GS origin, row/arrow bounds and fallback\n";
}
