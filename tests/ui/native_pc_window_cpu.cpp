// Production text suffix and retail-style guest chrome, without a GPU or retail assets.
#include "native_pc_window_fixture.hpp"
namespace ps2::at1_input_prompts {void accepted_input(Device){}}

namespace {
constexpr coords::DisplayMetrics display{1920,1080,1920,1080,1};
constexpr int display_x96(int x,bool wide) { return wide ? 80*96+72*x : 96*x; }

// A hover can move the arrow pair without replacing the page's row actions.
// Queue an input on the old picture and consume it after the new focus is shown.
void delayed_focus_click(bool wide,bool root,unsigned target) {
    Fixture f(display,wide);
    if(root) {
        using namespace at1::system_menu;
        static constexpr std::array<at1::pc_settings::Sprite,1> sprites{{
            {108,16,0,31,19,16,20,256,0,0}}};
        static constexpr std::array<Element,3> elements{{
            {PaintKind::sprite,{9,38,0,0},{},0,0,1,-1,-1,-1,1},
            {PaintKind::sprite,{85,47,0,0},{},0,0,1,1,-1,-1,8},
            {PaintKind::mirror,{373,47,0,0},{},0,0,1,1,-1,-1,9}}};
        f.binding.root_skin={elements,sprites};
        page::write(0xa7a778,0x80808080u);
        page::write(f.header+12,1u);page::write(f.owner,f.header+page::root_offset);
        page::native_slot(f.header+page::root_offset);
        f.cpu.r[16].d[0]=f.header+page::root_offset;
    }
    f.draw();const auto first=f.collect();f.present(first);
    auto &bridge=desktop_input::pointer_bridge();
    desktop_input::Surface surface{desktop_input::SurfaceKind::menu,777,first.frame,false,true,true};
    surface.can_hover=true;bridge.publish(surface);
    const auto row=root?Fixture::center(first.original[1].bounds64,64):Fixture::center(first.bounds[1]);
    bridge.hover_window(ps2::pc_frame,row.first,row.second,{0,0,65536,65536},display.revision);
    const auto hover=page::pointer_take();
    assert(hover && hover->hover && hover->row==1);
    page::write<std::uint16_t>(f.owner+f.binding.selected_offset,hover->row);
    f.draw();const auto next=f.collect();
    assert(next.generation==first.generation);
    const bool on_row=target==2;
    const auto [x,y]=on_row?row:root?Fixture::center(next.original[8+target].bounds64,64):
                                     Fixture::center(next.arrows[target]);
    const desktop_input::ClientViewport scene=wide?desktop_input::ClientViewport{0,0,1920,1080}:
                                                  desktop_input::ClientViewport{240,0,1440,1080};
    const auto press=[&] {
        return bridge.click_window(ps2::pc_frame,scene.x+x*scene.width/65536,y*scene.height/65536,
                                   scene,display.revision,false).generation;
    };
    assert(press());
    f.present(next);
    if(!on_row) {
        assert(!page::pointer_take()); // no arrow existed here when clicked
        assert(press());
    }
    const auto click=page::pointer_take();
    const int expected=on_row?int(!root):(target?1:-1);
    assert(click && !click->hover && click->row==1 && click->step==expected);
}

// Two draws can be in flight while the first row and its arrows are still
// on screen. Returning to that row must not invalidate the visible controls.
void visible_arrow_click(bool wide,unsigned side,bool round_trip) {
    Fixture f(display,wide);
    f.draw();const auto first=f.collect();f.present(first);
    assert(first.arrow_row==0);
    auto &bridge=desktop_input::pointer_bridge();
    desktop_input::Surface surface{desktop_input::SurfaceKind::menu,777,first.frame,false,true,true};
    surface.can_hover=true;bridge.publish(surface);
    if(round_trip)for(unsigned row:{1u,0u}) {
        const auto [x,y]=Fixture::center(first.bounds[row]);
        bridge.hover_window(ps2::pc_frame,x,y,{0,0,65536,65536},display.revision);
        f.update();
        assert(page::read<std::uint16_t>(f.owner+f.binding.selected_offset)==row);
        f.draw();const auto pending=f.collect();
        assert(pending.generation==first.generation && pending.arrow_row==row);
    }
    const auto [x,y]=Fixture::center(first.arrows[side]);
    assert(bridge.click(ps2::pc_frame,x,y,false).generation);
    if(!round_trip) {
        // A later acknowledgement with unchanged focus also owns the press.
        f.draw();const auto same=f.collect();f.present(same);
        assert(same.generation==first.generation && same.arrows==first.arrows);
    }
    const auto click=page::pointer_take();
    assert(click && !click->hover && click->row==0 && click->step==(side?1:-1));
}
}

int main() {
    for(bool wide:{false,true})for(bool root:{false,true})for(unsigned target:{0u,1u,2u})
        delayed_focus_click(wide,root,target);
    for(bool wide:{false,true})for(unsigned side:{0u,1u})for(bool round_trip:{false,true})
        visible_arrow_click(wide,side,round_trip);
    for(bool wide:{false,true}) {
        Fixture f(display,wide);
        const std::vector before(ps2::g_ram+f.header,ps2::g_ram+f.header+page::extra_bytes);
        f.draw();
        assert(std::equal(before.begin(),before.end(),ps2::g_ram+f.header));
        assert(captured.glyph_opacity==128);
        const auto row_count=at1::pc_settings::layout(f.host).count;
        const auto chrome=page::page_scene(f.cpu,f.binding,*page::prepared_page,16*(1728+179),16*(1824+52)).sprites;
        assert(chrome.size()==9*(row_count+2)+3*row_count+2);
        for(unsigned i=0;i<row_count;++i) {
            const auto &fill=chrome[i*9],&bezel=chrome[9*(row_count+2)+i*3];
            assert(fill.source.texture==108 && bezel.source.texture==57);
            // The dark border below the PC buttons used to cover four
            // source pixels outside both the fill and its hit region.
            assert(fill.fixed16.y==bezel.fixed16.y+4*16);
            assert(fill.fixed16.height+8*16==bezel.fixed16.height);
            assert(fill.fixed16.x==int((1728+179+(98+44*i/6)+4)*16));
            assert(fill.fixed16.x==bezel.fixed16.x+4*16);
        }
        assert(chrome[9*(row_count+1)].source.texture==55);
        assert(chrome[chrome.size()-2].mode==at1::pc_settings::SpriteMode::ordinary);
        assert(chrome.back().mode==at1::pc_settings::SpriteMode::mirrored);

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
                const int left=179+(98+44*i/6);
                const unsigned width=262;
                assert(r[0]==display_x96(left,wide) && r[2]==display_x96(left+width,wide));
                const auto &bezel=chrome[9*(row_count+2)+i*3].fixed16;
                assert(r[1]==(bezel.y/16-1824)*page::pointer_units);
                assert(r[3]-r[1]==bezel.height/16*page::pointer_units);
                const auto authored_x=page::text_style(i+1,f.binding).x;
                assert(179+authored_x==left+10);
                const auto q=std::find_if(captured.glyphs.begin(),captured.glyphs.end(),
                    [&](const auto &g){return captured.y+g.y==52+3+page::text_style(i+1,f.binding).y;});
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
        const auto next=f.collect();
        page::PointerSnapshot retained;
        assert(page::recover_pointer_source(next.frame,first.frame,display.revision,retained)==next.frame);
        assert(retained.bounds==first.bounds && retained.arrow_row==at1::pc_settings::row_count);
        assert(first.page!=next.page && first.page->model.selected==0 && next.page->model.selected==1);
        assert(page::pointer_matches(first,true));
        // Moving focus is allowed only with the exact latest admitted source.
        // A forged marker and changed setting value still revoke old actions.
        const auto source=f.header;
        const auto marker=page::read<std::uint8_t>(source);
        page::write<std::uint8_t>(source,marker^1);
        assert(!page::pointer_matches(first,true));
        page::write(source,marker);
        assert(page::pointer_matches(first,true));
        ++f.host.width;page::host_publish(f.host);f.draw();
        const auto changed=f.collect();
        assert(changed.generation!=first.generation);
        assert(!page::recover_pointer_source(changed.frame,first.frame,display.revision,retained));
    }
    // Hit the original visible arrow widgets; their measured bounds must
    // match the sprite sizes, including the widescreen adaptation.
    for(unsigned i:{0u,1u}) {
        Fixture f(display,true);f.draw();const auto p=f.collect();f.present(p);
        assert(p.arrow_row==0);
        const int x=179+(i?364:78),y=52+30,w=16,h=20;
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
        assert(bridge.click(ps2::pc_frame,n[2],y,false).owned);
        assert(!page::pointer_take());
        assert(bridge.click(ps2::pc_frame,n[2]-1,y,false).owned);
        const auto mouse=page::pointer_take();
        assert(mouse&&mouse->row==0&&!mouse->cancel&&mouse->step==1);
    }
    {
        Fixture f(display,true);f.draw();const auto p=f.collect();f.present(p);
        const auto [ax,ay]=Fixture::center(p.arrows[0]);
        assert(desktop_input::pointer_bridge().click(ps2::pc_frame,ax,ay,false).owned);
        page::write<std::uint32_t>(f.list,0);
        f.update();page::HostRequest request;assert(!page::host_take(request));
    }

    // Unadmitted source/font input stays with its native source author.
    // An owned canvas submission is mandatory; failure cannot replay a draw.
    // A fading glyph canvas is drawn without admitting mouse input.
    for(unsigned failure=0;failure<5;++failure) {
        Fixture f(display);
        if(failure==0)f.cpu.r[28].d[0]^=4;
        if(failure==1)accept=false;
        if(failure==2)page::write<std::uint8_t>(f.list,1);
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
        ++ps2::pc_frame;assert(!page::pointer_collect(ps2::pc_frame,display.revision,true));
        assert(calls==(failure==1||failure==4?1u:0u));
        if(failure==4)assert(captured.glyph_opacity==64);
    }
    std::cout<<"System PC page PASS: original chrome, native glyph composition, source origin, row/arrow bounds and mandatory submission\n";
}
