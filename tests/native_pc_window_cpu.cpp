// Actual native child producer, using the shared controlled source fixture.
#include "native_pc_window_fixture.hpp"
namespace ps2::at1_input_prompts {void accepted_input(Device){}}

int main() {
    std::array<coords::DisplayMetrics,5> displays{{{1920,1080,1920,1080,1},
        {1440,1080,1440,1080,2},{2560,1440,2560,1440,3},{1280,720,2560,1440,4},
        {1280,720,1600,900,5}}};
    std::array<coords::RectD,5> first_rows;
    for(unsigned n=0;n<displays.size();++n) {
        Fixture f(displays[n]);f.draw();
        assert(ui::valid(captured));assert(captured.frame==11&&captured.owner_epoch==page::view().epoch);
        assert(captured.space.width==(n==1?1440:1920)&&captured.space.height==1080);
        assert(captured.space.display==displays[n]);
        assert(captured.fills.front().bounds==coords::RectD(0,0,captured.space.width,1080));
        assert(captured.fills.front().rgba>>24==255); // complete modern modal picture
        assert(captured.glyphs.front().tile_size==48);
        bool body=false,fraction=false;
        for(const auto &q:captured.glyphs){body|=q.tile_size==40;fraction|=q.x!=std::floor(q.x);}
        assert(body&&fraction);
        // A source owner animation/GS origin does not translate modern anchors.
        const auto first=captured.glyphs.front();f.cpu.r[18].sd[0]+=16*7;f.cpu.r[17].sd[0]+=16*3;
        f.draw();assert(captured.glyphs.front().x==first.x&&captured.glyphs.front().y==first.y);
        auto p=f.collect();assert(p.native_canvas&&!p.root&&p.bounds[0]==(std::array<int,4>{}));
        first_rows[n]=p.logical_bounds[0];assert(p.arrow_row==0);
        for(const auto bounds:p.logical_bounds)
            assert(std::any_of(captured.fills.begin(),captured.fills.end(),[&](const auto &fill){return fill.bounds==bounds;}));
        for(unsigned i=0;i<2;++i) {
            const auto bounds=p.logical_arrows[i];const auto &glyph=captured.glyphs[captured.glyphs.size()-2+i];
            assert(glyph.x>=bounds.left&&glyph.x+glyph.tile_size<=bounds.right&&
                   glyph.y>=bounds.top&&glyph.y+glyph.tile_size<=bounds.bottom);
        }
        assert((p.logical_bounds[0].left+p.logical_bounds[0].right)/2==p.canvas_space.width/2);
        assert(!page::pointer_present(p,777)); // submit/game ACK is not native-layer proof
        ui::record_presented({p.frame,p.viewport,p.epoch+1},true);assert(!page::pointer_present(p,777));
        ui::record_presented({p.frame,p.viewport,p.epoch},false);assert(!page::pointer_present(p,777));
        f.present(p);
        const auto [x,y]=f.center(p,n);
        assert(desktop_input::pointer_bridge().click(ps2::pc_frame,x,y,false).owned);
        f.update();page::HostRequest request;
        constexpr std::array commands{page::Command::resolution,page::Command::fullscreen,page::Command::fps,
                                      page::Command::display,page::Command::audio};
        assert(page::host_take(request)&&request.command==commands[n]&&request.step==1);
        assert(page::host_complete(request,f.host,true));f.update();
    }
    assert(first_rows[0]==first_rows[2]&&first_rows[0]==first_rows[3]&&first_rows[0]==first_rows[4]); // 1080/1440/2x/1.25x DPI
    assert(first_rows[0].left==272&&first_rows[0].right==1648);
    assert(first_rows[1].left==104&&first_rows[1].right==1336); // genuine aspect-responsive row width

    // Half-open logical hit intervals and selected-row arrows use exactly the
    // geometry submitted above, including an event on the final normalized cell.
    {
        Fixture f(displays[0],true);f.draw();auto p=f.collect();f.present(p);
        const auto [x,y]=f.center(p,0);(void)x;
        const auto normalized=coords::normalized_bounds(p.canvas_space,p.logical_bounds[0]);
        unsigned row=99;bool cancel=false;int step=0;
        auto &bridge=desktop_input::pointer_bridge();
        assert(bridge.click(ps2::pc_frame,normalized[2],y,false).owned);
        assert(!page::pointer_take(row,cancel,&step));
        const auto arrow=p.logical_arrows[0];
        const int ax=int((arrow.left+arrow.right)*32768/p.canvas_space.width);
        const int ay=int((arrow.top+arrow.bottom)*32768/p.canvas_space.height);
        assert(bridge.click(ps2::pc_frame,ax,ay,false).owned);
        assert(page::pointer_take(row,cancel,&step)&&row==0&&!cancel&&step==-1);
        f.present(p);assert(bridge.click(ps2::pc_frame,normalized[2]-1,y,false).owned);
        assert(page::pointer_take(row,cancel,&step)&&row==0);
    }
    // Resize/DPI, including a malformed producer reusing a revision, retires
    // the captured physical-to-logical contract before another click can pass.
    for(bool bump:{false,true}) {
        Fixture f(displays[0]);f.draw();auto p=f.collect();f.present(p);
        auto changed=displays[0];changed.drawable_width+=80;if(bump)++changed.revision;
        f.publish(changed);assert(!page::pointer_present(p,777));
        unsigned row=99;bool cancel=false;assert(!page::pointer_take(row,cancel));
    }
    // Source drift, missing native render admission, invalid display and fade
    // never publish an interactive modern frame or mutate source page bytes.
    for(unsigned failure=0;failure<5;++failure) {
        Fixture f(displays[0]);
        if(failure==0)f.cpu.r[28].d[0]^=4;
        if(failure==1)accept=false;
        if(failure==2){auto invalid=displays[0];invalid.drawable_height=0;f.publish(invalid);}
        if(failure==3)font_ok=false;
        if(failure==4)page::write<std::uint8_t>(f.binding.fade,64);
        const std::vector before(ps2::g_ram+f.header,ps2::g_ram+f.header+page::extra_bytes);
        assert(page::draw_native_list(f.cpu,f.binding)==(failure==4?2:0));
        assert(std::equal(before.begin(),before.end(),ps2::g_ram+f.header));
        ++ps2::pc_frame;page::PointerSnapshot p;assert(!page::pointer_collect(ps2::pc_frame,displays[0].revision,p));
        if(failure==4)assert(captured.fills.front().rgba>>24==127);
    }
    std::cout<<"modern PC producer/pointer PASS: 1080 domain, aspect layout, DPI, source admission, exact layer receipt and revision\n";
}
