// Exercise the authenticated retail-list edge, the output lease, exact hit
// geometry and the existing EE→host transaction dispatch. No game or save IO.
#include "../upstream/runtime/runtime/src/at1_system_menu.cpp"
#include "pc_settings_page.hpp"
#include "native_input_coordinates.hpp"
#include <cassert>

namespace ps2 {
std::uint64_t clock_frame=20;
std::uint64_t frame_count(){return clock_frame;}
std::uint64_t frames_run(){return clock_frame;}
std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base{},g_watch_end{};
std::uint8_t slow_ld8(std::uint32_t){std::abort();}
std::uint16_t slow_ld16(std::uint32_t){std::abort();}
std::uint32_t slow_ld32(std::uint32_t){std::abort();}
void watch_hit(std::uint32_t,std::uint32_t,const char*){std::abort();}
void slow_st8(std::uint32_t,std::uint8_t){std::abort();}
void slow_st16(std::uint32_t,std::uint16_t){std::abort();}
void slow_st32(std::uint32_t,std::uint32_t){std::abort();}
void slow_st64(std::uint32_t,std::uint64_t){std::abort();}
}

int main() {
    namespace page=ps2::at1_system_menu;
    namespace model=at1::pc_settings;
    constexpr unsigned owner=0x10000,sp=0x20000,context=0x21000,viewport=4;
    page::PageBinding b{};
    b.owner_bytes=1600;b.wrapper_return_offset=24;b.wrapper_caller=0x1230;
    b.global_pointer=0x30000;b.native_list_caller=0x4560;b.native_list_resume=0x7890;b.fade=0x31000;
    b.selected_offset=1100;b.input=0x32000;b.update_caller=0xabcd;b.update_continuation=0xdef0;
    const auto h=owner+b.owner_bytes,list=h+page::child_offset;
    page::put(h,page::magic);page::put(h+4,owner);page::put(h+8,h+page::extra_bytes);page::put(h+12,2u);
    page::put(h+16,page::view().epoch);page::put<std::uint64_t>(h+40,b.wrapper_caller);
    page::put<std::uint64_t>(owner+b.wrapper_return_offset,b.wrapper_caller);
    page::put(owner,list);page::put<std::uint64_t>(sp+32,b.native_list_caller);
    page::put<std::uint64_t>(owner-16,b.update_caller);page::put<std::uint8_t>(b.fade,128);
    ps2::Cpu draw{};
    draw.r[16].d[0]=list;draw.r[19].d[0]=context;draw.r[29].d[0]=sp;draw.r[28].d[0]=b.global_pointer;
    auto &transport=desktop_input::pointer_bridge();
    transport.publish_environment({true,true,false,false,viewport});
    page::HostView v;v.available=v.output_page=true;v.width=2560;v.height=1440;
    page::host_publish(v);
    const auto saved=draw;
    assert(page::draw_native_list(draw,b)==2); // FIRST record skips every original plate and glyph (no installed GS sink)
    assert(std::memcmp(&saved,&draw,sizeof draw)==0);
    page::OutputPage panel;
    assert(!page::host_read_page(ps2::clock_frame,viewport,panel));
    assert(!page::host_read_page(ps2::clock_frame+1,viewport+1,panel));
    ++ps2::clock_frame;
    assert(page::host_read_page(ps2::clock_frame,viewport,panel));
    assert(panel.lease && panel.selected==0 && panel.view.width==2560 && !panel.title_origin && !panel.waiting);
    page::PointerSnapshot pointer;
    assert(page::pointer_collect(ps2::clock_frame,viewport,pointer));
    assert(pointer.bounds==model::output_layout(false).rows && pointer.arrows==model::output_layout(false).arrows(0));
    assert(!page::pointer_present(pointer,1)); // not painted on this present
    auto wrong=panel;++wrong.lease;page::host_page_painted(wrong);
    assert(!page::pointer_present(pointer,1));
    page::host_page_painted(panel);assert(page::pointer_present(pointer,1));
    assert(desktop_input::keyboard_navigation().active(ps2::clock_frame,transport.environment()));
    transport.publish({desktop_input::SurfaceKind::menu,1,ps2::clock_frame,false,true,true});
    const auto update=[&](unsigned result) {
        ps2::Cpu cpu{};cpu.r[16].d[0]=owner;cpu.r[29].d[0]=owner-32;cpu.r[31].d[0]=b.update_continuation;
        cpu.r[28].d[0]=b.global_pointer;cpu.r[2].d[0]=result;
        assert(page::update_page(cpu,b) && cpu.r[2].d[0]==0);
    };
    const auto rect=ps2::native_video::fit(2560,1440,false);
    const auto go=pc_settings_page::pixels(rect,pointer.arrows[0]);
    int nx=0,ny=0;
    assert(desktop_input::normalize_pointer({rect.x,rect.y,rect.width,rect.height},go.x+2,go.y+5,nx,ny));
    assert(transport.click(ps2::clock_frame,nx,ny,false).owned);update(0);
    page::HostRequest r;
    assert(page::host_take(r) && r.command==page::Command::resolution && r.step==-1);
    assert(page::draw_native_list(draw,b)==2);
    ++ps2::clock_frame;
    assert(page::host_read_page(ps2::clock_frame,viewport,panel) && panel.waiting);
    assert(!page::pointer_collect(ps2::clock_frame,viewport,pointer));
    assert(page::host_complete(r,v,true));update(0);
    page::put(b.input+8,32u);update(0);page::put(b.input+8,0u); // gamepad right; no host input handler
    assert(page::host_take(r) && r.command==page::Command::resolution && r.step==1);
    assert(page::host_complete(r,v,true));update(0);
    update(2);assert(page::host_take(r) && r.command==page::Command::cancel);
    assert(page::host_complete(r,v,true));update(0);
    assert(page::read<std::uint32_t>(owner)==h+page::root_offset);
    assert(!page::host_read_page(ps2::clock_frame,viewport,panel));
    assert(page::draw_native_list(draw,b)==0); // the old child record cannot publish after dismissal
    page::host_reset();assert(!page::host_read_page(ps2::clock_frame,viewport,panel));

    // Exact half-open agreement with the existing Q16 pointer normalization,
    // including first pixel outside/inside on non-integral drawable sizes.
    for(bool wide:{false,true})for(auto size:{std::pair{2560,1440},std::pair{1917,1079}}) {
        const auto v=ps2::native_video::fit(size.first,size.second,wide);
        const auto layout=model::output_layout(wide);
        const auto verify=[&](model::Box source) {
            const auto r=pc_settings_page::pixels(v,source);
            for (const int x:{r.x-1,r.x,r.x+r.width-1,r.x+r.width}) for (const int y:{r.y-1,r.y,r.y+r.height-1,r.y+r.height}) {
                assert(desktop_input::normalize_pointer({v.x,v.y,v.width,v.height},x,y,nx,ny));
                assert((x>=r.x&&x<r.x+r.width&&y>=r.y&&y<r.y+r.height)==
                    (nx*640ll*4>=source[0]*65536ll && nx*640ll*4<source[2]*65536ll &&
                     ny*448ll*4>=source[1]*65536ll && ny*448ll*4<source[3]*65536ll));
            }
        };
        for(unsigned i=0;i<layout.rows.size();++i)verify(layout.rows[i]);
        for(const auto &box:layout.arrows(0))verify(box);
    }
}
