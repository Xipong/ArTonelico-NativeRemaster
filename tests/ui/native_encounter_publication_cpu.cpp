// Exercise the real encounter admission against source publication state.
// The pinned ELF binds the public cold-boot path. The installed retail atlas
// is deliberately absent: reaching its explicit refusal proves only that the
// resource/caller checks passed, not successful canvas submission or rendering.
#include "at1_widescreen.hpp"
#include "at1_hud_source.hpp"
#include "at1_texture_manager.hpp"
#include "at1_window_ui.hpp"
#include "ps2/memory.hpp"
#include <array>
#include <bit>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "../fixtures/ee_ram_only.hpp"
namespace ps2::at1_widescreen {
struct EncounterFinishTest {
    static void complete(Patch &patch,Cpu &cpu,unsigned count) {
        namespace hud=::at1::hud_source;
        namespace window=::at1::window_ui;
        auto &input=patch.encounter_input_;
        input={};
        input.caller_stack=0x1e00000;
        input.frame=hud::source_frame();
        input.epoch=hud::epoch.load();
        input.draw.count=count;
        cpu.pc=at1_encounter_gauge::kDrawReturn;
        cpu.r[29].d[0]=input.caller_stack;
        cpu.r[31].d[0]=at1_encounter_gauge::kDrawReturn;
        auto &pending=patch.encounter_window_;
        pending={};
        pending.cpu=&cpu;
        pending.count=count;
        pending.canvas.space=window::space();
        pending.canvas.frame=input.frame;
        pending.canvas.owner_epoch=input.epoch;
        pending.canvas.layer=window::Layer::hud;
        pending.canvas.authored_hud_base=true;
        for(unsigned i=0;i<count;++i) {
            window::ImageQuad image;
            image.bounds={10.0+i,10,11.0+i,11};
            image.width=image.height=1;
            image.pixels={0xffffffffu};
            pending.canvas.images.push_back(std::move(image));
            auto &draw=pending.draws[i];
            draw.count=2;draw.frame=input.frame;
            draw.vertices[0].x=100+i;draw.context=i%2;
            hud::Vertex v{};
            v.owner=input.caller_stack-2384;v.frame=input.frame;v.epoch=input.epoch;
            v.display=pending.canvas.space.display;v.family=hud::Family::encounter;
            v.original=v.actual=100+i;
            draw.hud=hud::Pair{v,v};
        }
    }
};
}
namespace {
using namespace ps2;
namespace gauge=at1_encounter_gauge;
namespace manager=at1_texture_manager;
namespace transfer=at1_tim2_transfer;
namespace hud=::at1::hud_source;
namespace window=::at1::window_ui;
constexpr unsigned texture=0xae08e0,widget=0x1900000,context=0x1700000,stack=0x1e00000;
constexpr unsigned image_pixels=0x1d00000,palette_pixels=image_pixels+32768;
unsigned cases{},uploads{},canvases{};
bool accept_upload=true;
void check(bool value,const char *reason) {if(!value)throw std::runtime_error(reason);}
std::uint64_t frame() {return 77;}
std::vector<screen_source::Draw> finished_draws;
bool accept_canvas=true;

void check_finish() {
    using at1_widescreen::EncounterFinishTest;
    at1_widescreen::Patch patch;
    Cpu c{};
    hud::enabled=true;hud::frame_provider=frame;
    window::publish_display({1280,720,2560,1440,1});
    window::install(+[](window::Canvas canvas) {
        check(canvas.space.display==window::display(),"obsolete canvas reached receiver");
        check(canvas.encounter_base_draws==canvas.images.size(),"canvas source count");
        ++canvases;return accept_canvas;
    });
    screen_source::submit=+[](Cpu &,const screen_source::Draw &draw) {
        finished_draws.push_back(draw);return true;
    };
    const auto verify=[&](unsigned count,bool obsolete) {
        check(finished_draws.size()==count,"source materials lost or repeated");
        for(unsigned i=0;i<count;++i) {
            const auto &draw=finished_draws[i];
            check(draw.material_only && draw.vertices[0].x==100+i &&
                  draw.material.second_context==(i%2!=0),"source draw order/material changed");
            if(obsolete)check(!draw.hud,"obsolete visual advertised retirement");
            else check(draw.hud && draw.hud->first.family==hud::Family::encounter_retired &&
                       draw.hud->first.owner==stack && draw.hud->first.reserved==i+1,
                       "live retirement lost");
        }
        patch.finish_prepared_encounter(c);
        check(finished_draws.size()==count,"finish replayed a completed group");
        finished_draws.clear();
    };
    for(unsigned count:{2u,3u}) {
        auto prior=canvases;
        EncounterFinishTest::complete(patch,c,count);
        patch.finish_prepared_encounter(c);
        check(canvases==prior+1,"live canvas not submitted");verify(count,false);
        // Focus changes revoke the revision without changing dimensions.
        EncounterFinishTest::complete(patch,c,count);
        auto display=window::display();++display.revision;window::publish_display(display);
        patch.finish_prepared_encounter(c);
        check(canvases==prior+1,"focus loss submitted obsolete canvas");verify(count,true);
        // Resize is the same asynchronous revocation with different geometry.
        EncounterFinishTest::complete(patch,c,count);
        ++display.revision;--display.drawable_width;window::publish_display(display);
        patch.finish_prepared_encounter(c);
        check(canvases==prior+1,"resize submitted obsolete canvas");verify(count,true);
        EncounterFinishTest::complete(patch,c,count);
        patch.finish_prepared_encounter(c);
        check(canvases==prior+2,"next valid group did not recover");verify(count,false);
    }
    EncounterFinishTest::complete(patch,c,3);
    c.pc=0;
    bool rejected=false;
    try {patch.finish_prepared_encounter(c);}catch(const std::runtime_error &e) {
        rejected=std::string(e.what())=="Native encounter source invocation changed";
    }
    check(rejected && finished_draws.empty(),"source proof was weakened");
    EncounterFinishTest::complete(patch,c,3);
    accept_canvas=false;rejected=false;
    try {patch.finish_prepared_encounter(c);}catch(const std::runtime_error &e) {
        rejected=std::string(e.what())=="Native encounter canvas submission failed";
    }
    check(rejected && finished_draws.empty(),"real receiver refusal was hidden");
    std::cout<<"encounter finish: live, focus revocation, resize, recovery and strict refusals\n";
}
bool consume(Cpu &,unsigned display,const transfer::Upload &value) {
    check(display==0 && value.source.object==texture && value.valid(),"publication identity");
    check(value.pixels.data()==g_ram+(value.source.part ? palette_pixels+1024*value.source.bank : image_pixels),
          "publication lost the source payload");
    const std::vector<std::uint8_t> retained(value.pixels.begin(),value.pixels.end());
    check(retained.front()==0x37 && retained.back()==0x37,"publication payload bytes");
    ++uploads;return accept_upload;
}
struct Input {Cpu cpu;gauge::PreparedDraw draw;};
Input prepared(unsigned progress=37,std::uint32_t obsolete=0) {
    transfer::invalidate(texture);
    accept_upload=true;
    std::memset(g_ram+texture,0,manager::stride);
    st32(texture,obsolete);st32(texture+4,obsolete);
    st16(texture+8,0x13);st16(texture+10,0);st16(texture+16,1);
    st16(texture+22,256);st16(texture+24,128);st16(texture+26,256);
    st32(texture+96,image_pixels);st32(texture+100,palette_pixels);
    std::memset(g_ram+image_pixels,0x37,32768+2048);
    Input input{};
    auto &c=input.cpu;
    c.budget=1000000;c.pc=0x119060;
    c.r[29].d[0]=stack;c.r[31].d[0]=gauge::kDrawReturn;
    c.r[4].d[0]=c.r[18].d[0]=context;c.r[16].d[0]=100;c.r[17].d[0]=widget;
    st64(stack+40,0x199a7c);st32(context+80,1);
    st16(widget+36,1);st8(widget+87,std::uint8_t(progress));
    st32(widget+4,(1728-3)*16+9);st32(widget+8,(1824+6)*16+4);
    st32(widget+64,std::bit_cast<std::uint32_t>(128.f));
    gauge::prepare_fill(c);
    check(gauge::capture_prepared_draw(c,input.draw),"real prepared encounter source");
    check(input.draw.count==(progress ? 3u : 2u),"prepared draw count");
    return input;
}
void publish(Input &input,bool palette,unsigned bank=0) {
    const auto value=manager::image_payload(texture,palette,bank).observe();
    check(transfer::publish(input.cpu,0,value)==accept_upload,"publication result");
}
void check_camp_footer(at1_widescreen::Patch &patch) {
    namespace coords=::at1::ui_coordinates::source;
    constexpr unsigned sp=stack-2384, footer=stack+44676, base=0x418500;
    constexpr unsigned x0=1728*16, x1=(1728+640)*16;
    constexpr unsigned y0=(1824+404)*16, y1=(1824+448)*16;
    st64(sp+2216,0x1163f4);st64(sp+2256,0x11907c);
    st64(sp+2272,0x11e4e8);st64(sp+2304,0x11e430);
    st64(sp+2320,footer);st64(sp+2336,0x2c5678);st64(sp+2368,0x2bf644);
    st32(footer,base);st32(footer+76,404);st32(footer+96,1);st32(footer+100,1);
    st64(sp-80+40,base);st64(sp-80+64,0x116940);
    Cpu c{};c.r[29].d[0]=sp;c.r[31].d[0]=0x1163f4;c.r[6].d[0]=x0;
    check(patch.begin_frame(frame()),"open real camp layout frame");
    at1_widescreen::Patch classic;
    for(const float scale:{1.f,0.8333333f,0.75f,0.5714286f}) {
        ::at1::camera::publish_x_scale(scale);
        c.r[5].d[0]=base+2*48;
        const auto timer_origin=patch.camp_timer_x(c);
        if(scale==1.f)check(classic.camp_timer_x(c)==timer_origin,"scene-only camp lost timer clearance");
        // The camp may retain the authored gauge on the scene instead of
        // moving it to the window edge. Neither owner may cover the clock.
        for(const auto anchor:{coords::Anchor::center,coords::Anchor::right}) {
            const auto displacement=double(std::int64_t(timer_origin)-x0)/16.0;
            const auto digit_right=coords::wide_x(624+displacement,coords::Anchor::center,scale);
            const auto gauge_left=coords::wide_x(436,anchor,scale);
            const auto gap=gauge_left-digit_right;
            check(gap>=16*scale-0.01 && timer_origin<=x0,"timer separation from the visible gauge");
            check(448+displacement>=0,"camp timer left the footer");
        }
        for(unsigned row=2;row<=6;++row) {
            c.r[5].d[0]=base+row*48;
            check(patch.camp_timer_x(c)==timer_origin,"timer ink and digits use different origins");
        }
        c.r[5].d[0]=base+48;
        check(patch.camp_timer_x(c)==x0,"unrelated footer label moved");

        screen_source::Draw plate;
        plate.frame=frame();plate.count=2;plate.textured=true;
        plate.vertices[0].x=x0;plate.vertices[0].y=y0;
        plate.vertices[1].x=x1;plate.vertices[1].y=y1;
        plate.vertices[0].u=1384;plate.vertices[1].u=1512;
        c.r[29].d[0]=sp-80;
        auto native=plate;
        patch.screen_draw(c,0x4120a4,6,native);
        const auto left=coords::wide_x(double(native.vertices[0].x)/16-1728,coords::Anchor::center,scale);
        const auto right=coords::wide_x(double(native.vertices[1].x)/16-1728,coords::Anchor::center,scale);
        check(left<=0.01 && left>-0.07 && right>=639.99 && right<640.07,"camp tile does not cover the aperture");
        check(native.vertices[0].y==y0 && native.vertices[1].y==y1 &&
              native.vertices[0].u==1384 && native.vertices[1].u==1512,"camp tile changed source samples");
        st64(sp+2368,0x2bf664); // Ordinary field main menu shares this footer.
        native=plate;
        patch.screen_draw(c,0x4120a4,6,native);
        if(scale==1.f)
            check(native.vertices[0].x==x0 && native.vertices[1].x==x1,"classic field footer moved");
        else {
            check(native.vertices[0].x<x0 && native.vertices[1].x>x1,
                  "ordinary field footer did not cover wider sides");
        }
        c.r[29].d[0]=sp;c.r[5].d[0]=base+2*48;
        const auto ordinary_origin=patch.camp_timer_x(c);
        check(classic.camp_timer_x(c)==x0,"scene-only ordinary timer moved");
        if(scale==1.f)check(ordinary_origin==x0,"classic field timer moved");
        else {
            const auto displacement=double(std::int64_t(ordinary_origin)-x0)/16.0;
            const auto digit_right=coords::wide_x(624+displacement,coords::Anchor::center,scale);
            check(std::abs(digit_right-(640-16*scale))<=0.07,"ordinary field timer lost its right inset");
        }
        for(unsigned row=2;row<=6;++row) {
            c.r[5].d[0]=base+row*48;
            check(patch.camp_timer_x(c)==ordinary_origin,"ordinary field timer members split");
        }
        st64(sp+2368,0x2dbc6c); // Shop shares the footer atlas, but not the field owner.
        check(patch.camp_timer_x(c)==x0,"unrelated shop timer moved");
        c.r[29].d[0]=sp-80;
        native=plate;
        patch.screen_draw(c,0x4120a4,6,native);
        check(native.vertices[0].x==x0 && native.vertices[1].x==x1,"unrelated shop footer moved");
        c.r[29].d[0]=sp;c.r[5].d[0]=base+2*48;
        st64(sp+2368,0x2bf644);
    }
    ::at1::camera::publish_x_scale(0.75f);
    st16(base+3*48+4,575);
    check(patch.camp_timer_x(c)==x0,"mutated timer table survived cached witness");
    st16(base+3*48+4,576);
    check(patch.camp_timer_x(c)!=x0,"restored timer table did not recover");
    st64(sp+2368,0x2bf664);
    check(patch.camp_timer_x(c)>x0,"ordinary source fixture missing");
    const auto code=ld32(0x2bf65c);
    st32(0x2bf65c,0);
    check(patch.camp_timer_x(c)==x0,"unrecognized ordinary producer survived cached witness");
    st32(0x2bf65c,code);
    check(patch.camp_timer_x(c)>x0,"restored ordinary producer did not recover");
    patch.finish_frame(frame());
}
using Admission=at1_widescreen::Patch::EncounterAdmission;
void check_admission(at1_widescreen::Patch &patch,Input &input,const std::string &name,Admission expected,bool synchronous=true) {
    const std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize);
    std::array<std::uint8_t,kScratchpadSize> scratch;
    std::array<std::uint8_t,sizeof(Cpu)> cpu;
    std::memcpy(scratch.data(),g_spr,scratch.size());
    std::memcpy(cpu.data(),&input.cpu,cpu.size());
    const auto prior_uploads=uploads;
    check(patch.bind_prepared_encounter(input.cpu,&input.draw,synchronous)==expected,name.c_str());
    // Every case either fails a real admission constraint or reaches the
    // missing installed atlas. A refused group must never retain a finish.
    patch.finish_prepared_encounter(input.cpu);
    check(!canvases && !patch.native_encounter_draws(),"refused group published a canvas");
    check(uploads==prior_uploads,"admission unexpectedly published a resource");
    check(!std::memcmp(cpu.data(),&input.cpu,cpu.size()),"admission changed CPU");
    check(!std::memcmp(ram.data(),g_ram,ram.size()),"admission changed RAM");
    check(!std::memcmp(scratch.data(),g_spr,scratch.size()),"admission changed scratchpad");
    ++cases;
}
}
int main(int argc,char **argv) {try {
    if(argc==2 && std::string(argv[1])=="--finish") {check_finish();return 0;}
    check(argc==2,"retail ELF path required");
    std::ifstream file(argv[1],std::ios::binary);
    const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(file)),{});
    check(elf.size()==9974324,"retail ELF size");
    // The real cold-boot bind below authenticates the complete file and all
    // source witnesses in its single file-backed retail load segment.
    std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
    std::memset(g_spr,0x93,kScratchpadSize);
    at1_widescreen::Patch patch;
    std::string error;
    check(patch.bind_cold_boot(elf,error),error.c_str());
    hud::enabled=true;hud::frame_provider=frame;
    window::install(+[](window::Canvas) {++canvases;return true;});
    transfer::submit=consume;
    source_memory_revision::replace_ram(g_ram);
    check_camp_footer(patch);

    // The authenticated ordinary field is a resource hint even when no
    // renderer or native HUD can admit its draw. Camp/foreign callers cannot
    // train that hint, and none of these observations modifies CPU/RAM.
    {
        static unsigned hints=0;
        gauge::field_resources=+[]() noexcept {++hints;};
        hud::enabled=false;
        auto input=prepared();
        st64(stack+80,0);
        check_admission(patch,input,"field_resource_hint_without_hud",Admission::hud_transport_disabled);
        check(hints==1,"field did not prepare shared battle resources before transition");
        st64(stack+80,0x2bf634);
        check_admission(patch,input,"camp_is_not_field_resource_hint",Admission::hud_transport_disabled);
        st64(stack+80,0);st64(stack+40,0x199a80);
        check_admission(patch,input,"foreign_resource_hint",Admission::hud_transport_disabled);
        check(hints==1,"camp or foreign caller issued battle resource hint");
        gauge::field_resources=nullptr;
        hud::enabled=true;
    }

    // Both obsolete signed flags and both source list lengths are irrelevant
    // to readiness. Only the successfully published image and selected palette
    // permit the non-allocating synchronous branch.
    for(unsigned progress:{0u,37u})for(auto obsolete:{0u,0xffffffffu})for(unsigned ready=0;ready<4;++ready) {
        auto input=prepared(progress,obsolete);
        if(ready&1u)publish(input,false);
        if(ready&2u)publish(input,true);
        check_admission(patch,input,"matrix/"+std::to_string(input.draw.count)+"/"+
             (obsolete ? "poisoned" : "zero")+"/"+std::to_string(ready),
             ready==3 ? Admission::installed_atlas_missing : Admission::texture_not_published);
    }
    auto input=prepared();accept_upload=false;
    publish(input,false);publish(input,true);check_admission(patch,input,"receiver_refused",Admission::texture_not_published);
    input=prepared();publish(input,false);publish(input,true);
    transfer::invalidate(texture,0);check_admission(patch,input,"image_revoked",Admission::texture_not_published);
    input=prepared();publish(input,false);publish(input,true);
    transfer::invalidate(texture,1);check_admission(patch,input,"palette_revoked",Admission::texture_not_published);
    input=prepared();publish(input,false);publish(input,true);
    transfer::reset_publications();check_admission(patch,input,"renderer_reset",Admission::texture_not_published);
    input=prepared();publish(input,false);publish(input,true,1);
    st16(texture+304,1);check_admission(patch,input,"bank_uncommitted",Admission::texture_not_published);
    input=prepared();publish(input,false);publish(input,true);
    st16(texture+304,1);st16(texture+306,1);check_admission(patch,input,"bank_unpublished",Admission::texture_not_published);
    input=prepared(37,0xffffffffu);st16(texture+16,0);st16(texture+8,0);st16(texture+22,64);
    publish(input,false);check_admission(patch,input,"direct_color_image",Admission::installed_atlas_missing);
    input=prepared();publish(input,false);publish(input,true);
    st16(texture+16,2);check_admission(patch,input,"palette_count",Admission::texture_not_published);
    input=prepared();publish(input,false);publish(input,true);
    st16(texture+26,513);check_admission(patch,input,"descriptor_bound",Admission::texture_not_published);
    input=prepared();publish(input,false);publish(input,true);
    st64(stack+40,0x199a80);check_admission(patch,input,"foreign_caller",Admission::retail_wrapper_or_list_end);
    input=prepared();publish(input,false);publish(input,true);
    st32(context+80,0);check_admission(patch,input,"foreign_context",Admission::field_ui_context);
    input=prepared();publish(input,false);publish(input,true);
    input.cpu.budget=4095;check_admission(patch,input,"insufficient_budget",Admission::call_budget);
    input=prepared();publish(input,false);publish(input,true);
    check_admission(patch,input,"nested_call",Admission::call_depth,false);
    input=prepared();publish(input,false);publish(input,true);
    st64(stack+80,0x2bf634);check_admission(patch,input,"wide_camp",Admission::installed_atlas_missing);
    std::cout<<cases<<" real encounter admission cases; atlas/finish rendering not exercised\n";
    return 0;
} catch(const std::exception &error) {std::cerr<<error.what()<<'\n';return 1;}}
