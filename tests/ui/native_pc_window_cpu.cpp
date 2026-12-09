// Production text suffix and retail-style guest chrome, without a GPU or retail assets.
#include "native_pc_window_fixture.hpp"
namespace ps2::at1_input_prompts {void accepted_input(Device){}}

namespace {
constexpr coords::DisplayMetrics display{1920,1080,1920,1080,1};
constexpr int display_x96(int x,bool wide) { return wide ? 80*96+72*x : 96*x; }
void check_chrome(const Fixture &f,unsigned slot,unsigned art) {
    const auto widget=f.widget(slot);
    const auto sprite=page::read<std::uint32_t>(widget);
    const auto original=Fixture::sprites[art];
    assert(page::read<std::uint16_t>(widget+8)==0); // visible through the guest renderer
    assert(page::read<std::uint16_t>(widget+12)==Fixture::widget_types[art]);
    assert(page::read<std::uint32_t>(widget+24)==0x80808080u+art);
    assert(sprite==original); // no resolution-dependent clone or compression
}
}

int main() {
    for(bool wide:{false,true}) {
        Fixture f(display,wide);
        const std::vector before(ps2::g_ram+f.widget(0),ps2::g_ram+f.header+page::extra_bytes);
        f.draw();
        assert(std::equal(before.begin(),before.end(),ps2::g_ram+f.widget(0)));
        assert(captured.glyph_opacity==128);
        const auto row_count=at1::pc_settings::layout(f.host).count;
        for(unsigned i=0;i<page::plates;++i) {
            if(i<row_count||i==page::rows)check_chrome(f,i,0);
            else assert(page::read<std::uint16_t>(f.widget(i)+8)==0xffff);
            if(i<row_count)check_chrome(f,page::bezel_slot+i,2);
            else assert(page::read<std::uint16_t>(f.widget(page::bezel_slot+i)+8)==0xffff);
            if(i && i<row_count) {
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
        const auto glyph_x=captured.x+captured.glyphs.front().x;
        const auto glyph_y=captured.y+captured.glyphs.front().y;
        const auto p=f.collect();
        assert(!p.root&&p.owner==Fixture::owner&&p.epoch==page::view().epoch);
        f.cpu.r[18].sd[0]+=12*16;f.cpu.r[17].sd[0]+=3*16;
        f.draw();const auto moved=f.collect();
        assert(captured.x+captured.glyphs.front().x==glyph_x+12);
        assert(captured.y+captured.glyphs.front().y==glyph_y+3);
        for(unsigned i=0;i<row_count;++i) {
            const auto r=p.bounds[i];assert(r[0]<r[2]&&r[1]<r[3]);
            {
                const auto widget=f.widget(i);
                const int left=179+page::read<std::uint16_t>(widget+4);
                const auto width=page::read<std::uint32_t>(widget+16);
                assert(width==(wide?384u:322u) && page::read<std::uint32_t>(f.widget(page::bezel_slot+i)+16)==width);
                assert(r[0]==display_x96(left,wide) && r[2]==display_x96(left+width,wide));
                const auto authored_x=page::read<std::uint16_t>(f.list+(i+1)*48+4);
                assert(179+authored_x==left+10);
                const auto q=std::find_if(captured.glyphs.begin(),captured.glyphs.end(),
                    [&](const auto &g){return captured.y+g.y==52+3+page::text_style(i+1,f.binding,wide).y;});
                assert(q!=captured.glyphs.end());
                assert(captured.x+q->x>=179+12+authored_x);
                if(i<4)assert(captured.x+q->x==179+12+authored_x); // two-column rows
                const auto last=std::find_if(captured.glyphs.rbegin(),captured.glyphs.rend(),
                    [&](const auto &g){return g.y==q->y;});
                assert(last!=captured.glyphs.rend());
                assert(captured.x*24+ui::right24(*last)<=(left+12+int(width)-10)*24);
            }
            const auto dx=display_x96(12,wide)-display_x96(0,wide);
            assert(moved.bounds[i]==(std::array{r[0]+dx,r[1]+3*page::pointer_units,
                                               r[2]+dx,r[3]+3*page::pointer_units}));
        }
        for(unsigned i=row_count;i<page::rows;++i)
            assert((p.bounds[i]==std::array<int,4>{} && moved.bounds[i]==std::array<int,4>{}));
    }

    {
        Fixture f(display,true);f.draw();const auto p=f.collect();f.present(p);
        const auto [x,y]=Fixture::center({display_x96(179+142,true),page::pointer_units*(52+302),
                                        display_x96(179+142+262,true),page::pointer_units*(52+346)});
        assert(desktop_input::pointer_bridge().click(ps2::pc_frame,x,y,false).owned);
        f.update();page::HostRequest request;assert(!page::host_take(request));
    }

    {
        Fixture f(display,true);
        f.draw();
        page::record_pointer_source(ps2::pc_frame+1,display.revision,true);
        const auto first=f.collect();
        f.present(first);
        desktop_input::Surface surface{desktop_input::SurfaceKind::menu,777,first.frame,false,true,true};
        surface.can_hover=true;
        auto &bridge=desktop_input::pointer_bridge();
        bridge.publish(surface);
        const auto [x,y]=Fixture::center(first.bounds[1]);
        bridge.hover_window(ps2::pc_frame,x,y,{0,0,65536,65536},display.revision);
        f.update();
        assert(page::read<std::uint16_t>(f.owner+f.binding.selected_offset)==1);
        f.draw();
        page::record_pointer_source(ps2::pc_frame+1,display.revision,true);
        const auto next=f.collect();
        page::PointerSnapshot retained;
        assert(page::recover_pointer_source(next.frame,first.frame,display.revision,retained)==next.frame);
        assert(retained.bounds==first.bounds && retained.arrow_row==at1::pc_settings::row_count);
        assert(first.page!=next.page && first.page->model.selected==0 && next.page->model.selected==1);
        assert(page::pointer_matches(first,true));
        // Moving focus is allowed only with the exact latest admitted source.
        // A forged marker and changed setting value still revoke old actions.
        const auto source=page::string_address(f.header,1);
        const auto marker=page::read<std::uint8_t>(source);
        page::write<std::uint8_t>(source,'>');
        assert(!page::pointer_matches(first,true));
        page::write(source,marker);
        assert(page::pointer_matches(first,true));
        ++f.host.width;page::host_publish(f.host);f.draw();
        page::record_pointer_source(ps2::pc_frame+1,display.revision,true);
        const auto changed=f.collect();
        assert(changed.generation!=first.generation);
        assert(!page::recover_pointer_source(changed.frame,first.frame,display.revision,retained));
    }
    // Hit the original visible arrow widgets; their measured bounds must
    // match the sprite sizes, including the widescreen adaptation.
    for(unsigned i:{0u,1u}) {
        Fixture f(display,true);f.draw();const auto p=f.collect();f.present(p);
        assert(p.arrow_row==0);
        const auto widget=f.widget(page::arrow_slot+i),sprite=page::read<std::uint32_t>(widget);
        const int x=179+page::read<std::uint16_t>(widget+4),y=52+page::read<std::uint16_t>(widget+6);
        const int w=page::read<std::uint16_t>(sprite+10),h=page::read<std::uint16_t>(sprite+12);
        assert(p.arrows[i]==(std::array{display_x96(x,true),y*page::pointer_units,
                                       display_x96(x+w,true),(y+h)*page::pointer_units}));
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

    // Unadmitted source/font input stays with its native source author.
    // An owned canvas submission is mandatory; failure cannot replay a draw.
    // A fading glyph canvas is drawn without admitting mouse input.
    for(unsigned failure=0;failure<5;++failure) {
        Fixture f(display);
        if(failure==0)f.cpu.r[28].d[0]^=4;
        if(failure==1)accept=false;
        if(failure==2)page::write<std::uint8_t>(f.list+28,1);
        if(failure==3)font_ok=false;
        if(failure==4)page::write<std::uint8_t>(f.binding.fade,64);
        const std::vector before(ps2::g_ram+f.header,ps2::g_ram+f.header+page::extra_bytes);
        bool refused=false;
        try {
            assert(page::draw_native_list(f.cpu,f.binding)==(failure==4?2:0));
        } catch(const std::runtime_error &error) {
            refused=true;
            assert(std::string_view(error.what())=="owned native System text submission refused");
        }
        assert(refused==(failure==1));
        assert(std::equal(before.begin(),before.end(),ps2::g_ram+f.header));
        ++ps2::pc_frame;page::PointerSnapshot p;assert(!page::pointer_collect(ps2::pc_frame,display.revision,p));
        assert(calls==(failure==1||failure==4?1u:0u));
        if(failure==4)assert(captured.glyph_opacity==64);
    }
    std::cout<<"System PC page PASS: original chrome, native glyph composition, source origin, row/arrow bounds and mandatory submission\n";
}
