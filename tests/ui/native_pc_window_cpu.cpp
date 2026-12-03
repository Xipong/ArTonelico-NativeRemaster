// Production native PC panel and presented hit regions with controlled sinks.
#include "native_pc_window_fixture.hpp"
namespace ps2::at1_input_prompts {void accepted_input(Device){}}

namespace {
constexpr coords::DisplayMetrics display{1920,1080,1920,1080,1};
constexpr int display_x96(int x,bool wide) { return wide ? 80*96+72*x : 96*x; }
}

int main() {
    for(bool wide:{false,true}) {
        Fixture f(display,wide);
        const std::vector before(ps2::g_ram+f.widget(0),ps2::g_ram+f.header+page::extra_bytes);
        f.draw();
        assert(std::equal(before.begin(),before.end(),ps2::g_ram+f.widget(0)));
        assert(captured.glyph_opacity==128);
        assert(captured.chrome.size()>=10 && captured.glyphs.size()>40);

        // A moving guest wrapper has no effect on the panel or hit regions.
        const auto glyph_x=captured.x+captured.glyphs.front().x;
        const auto glyph_y=captured.y+captured.glyphs.front().y;
        const auto p=f.collect();
        assert(!p.root&&p.owner==Fixture::owner&&p.epoch==page::view().epoch);
        f.cpu.r[18].sd[0]+=12*16;f.cpu.r[17].sd[0]+=3*16;
        f.draw();const auto same=f.collect();
        assert(captured.x+captured.glyphs.front().x==glyph_x);
        assert(captured.y+captured.glyphs.front().y==glyph_y);
        assert(p.bounds==same.bounds && p.arrows==same.arrows);
        const auto pix=[&](unsigned x,unsigned y) {
            for (auto r=captured.chrome.rbegin();r!=captured.chrome.rend();++r)
                if (r->x0<=x && x<r->x1 && r->y0<=y && y<r->y1) return r->rgba;
            return 0u;
        };
        // Exercise the current focus visually. The second row keeps the panel
        // fill until focus moves there, then the former first row loses ink.
        const auto row_center=[&](auto &bounds) {
            const int midpoint=(bounds[1]+bounds[3])/2/page::pointer_units;
            return unsigned(midpoint-captured.y);
        };
        const auto y0=row_center(p.bounds[0]),y1=row_center(p.bounds[1]);
        const auto focus=pix(40,y0),rest=pix(40,y1);
        assert(focus!=rest);
        page::write<std::uint16_t>(Fixture::owner+f.binding.selected_offset,1);
        f.draw();const auto moved=f.collect();
        assert(moved.bounds==p.bounds && moved.arrow_row==1);
        assert(pix(40,y0)==rest && pix(40,y1)==focus);
    }

    {
        Fixture f(display,true);f.draw();const auto p=f.collect();f.present(p);
        const int help_y=captured.y+int(captured.height)-28;
        const auto [x,y]=Fixture::center({display_x96(captured.x,true),page::pointer_units*help_y,
                                        display_x96(captured.x+int(captured.width),true),page::pointer_units*(help_y+10)});
        assert(desktop_input::pointer_bridge().click(ps2::pc_frame,x,y,false).owned);
        f.update();page::HostRequest request;assert(!page::host_take(request));
    }

    // Both aspects use the same commands and the actual presented controls.
    for(bool wide:{false,true})for(unsigned i:{0u,1u}) {
        Fixture f(display,wide);f.draw();const auto p=f.collect();f.present(p);
        assert(p.arrow_row==0);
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
        page::write<std::uint16_t>(Fixture::owner+f.binding.selected_offset,1);
        f.update();page::HostRequest request;assert(!page::host_take(request));
    }

    // Unadmitted source/font input stays with its native source author.
    // An owned canvas submission is mandatory; failure cannot replay a draw.
    // A fading glyph canvas is drawn without admitting mouse input.
    for(unsigned failure=0;failure<5;++failure) {
        Fixture f(display);
        if(failure==0)f.cpu.r[28].d[0]^=4;
        if(failure==1)accept=false;
        if(failure==2)page::write<std::uint8_t>(f.list+12,1);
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
    std::cout<<"System PC page PASS: native chrome, focus pixels, full row targets and submission\n";
}
