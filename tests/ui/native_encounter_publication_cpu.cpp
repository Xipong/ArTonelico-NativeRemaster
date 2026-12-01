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

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
bool g_watch_on=false;std::uint32_t g_watch_base{},g_watch_end{};
void watch_hit(std::uint32_t,std::uint32_t,const char*) {throw std::runtime_error("unexpected watch");}
#define LOAD(N,T) T slow_ld##N(std::uint32_t) {throw std::runtime_error("unexpected slow load");}
#define STORE(N,T) void slow_st##N(std::uint32_t,T) {throw std::runtime_error("unexpected slow store");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
#undef LOAD
#undef STORE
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
    const auto value=manager::image(texture,palette,bank);
    check(transfer::publish(input.cpu,0,value)==accept_upload,"publication result");
}
void bind(at1_widescreen::Patch &patch,Input &input,const std::string &name,bool synchronous=true) {
    const std::vector<std::uint8_t> ram(g_ram,g_ram+kRamSize);
    std::array<std::uint8_t,kScratchpadSize> scratch;
    std::array<std::uint8_t,sizeof(Cpu)> cpu;
    std::memcpy(scratch.data(),g_spr,scratch.size());
    std::memcpy(cpu.data(),&input.cpu,cpu.size());
    const auto prior_uploads=uploads;
    std::fprintf(stderr,"[encounter-case] %s\n",name.c_str());
    patch.bind_prepared_encounter(input.cpu,&input.draw,synchronous);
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
    window::install(+[](const window::Canvas &) {++canvases;return true;});
    transfer::submit=consume;

    // Both obsolete signed flags and both source list lengths are irrelevant
    // to readiness. Only the successfully published image and selected palette
    // permit the non-allocating synchronous branch.
    for(unsigned progress:{0u,37u})for(auto obsolete:{0u,0xffffffffu})for(unsigned ready=0;ready<4;++ready) {
        auto input=prepared(progress,obsolete);
        if(ready&1u)publish(input,false);
        if(ready&2u)publish(input,true);
        bind(patch,input,"matrix/"+std::to_string(input.draw.count)+"/"+
             (obsolete ? "poisoned" : "zero")+"/"+std::to_string(ready));
    }
    auto input=prepared();accept_upload=false;
    publish(input,false);publish(input,true);bind(patch,input,"receiver_refused");
    input=prepared();publish(input,false);publish(input,true);
    transfer::invalidate(texture,0);bind(patch,input,"image_revoked");
    input=prepared();publish(input,false);publish(input,true);
    transfer::invalidate(texture,1);bind(patch,input,"palette_revoked");
    input=prepared();publish(input,false);publish(input,true);
    transfer::reset_publications();bind(patch,input,"renderer_reset");
    input=prepared();publish(input,false);publish(input,true,1);
    st16(texture+304,1);bind(patch,input,"bank_uncommitted");
    input=prepared();publish(input,false);publish(input,true);
    st16(texture+304,1);st16(texture+306,1);bind(patch,input,"bank_unpublished");
    input=prepared(37,0xffffffffu);st16(texture+16,0);st16(texture+8,0);st16(texture+22,64);
    publish(input,false);bind(patch,input,"direct_color_image");
    input=prepared();publish(input,false);publish(input,true);
    st16(texture+16,2);bind(patch,input,"palette_count");
    input=prepared();publish(input,false);publish(input,true);
    st16(texture+26,513);bind(patch,input,"descriptor_bound");
    input=prepared();publish(input,false);publish(input,true);
    st64(stack+40,0x199a80);bind(patch,input,"foreign_caller");
    input=prepared();publish(input,false);publish(input,true);
    st32(context+80,0);bind(patch,input,"foreign_context");
    input=prepared();publish(input,false);publish(input,true);
    input.cpu.budget=4095;bind(patch,input,"insufficient_budget");
    input=prepared();publish(input,false);publish(input,true);
    bind(patch,input,"nested_call",false);
    std::cout<<cases<<" real encounter admission cases; atlas/finish rendering not exercised\n";
    return 0;
} catch(const std::exception &error) {std::cerr<<error.what()<<'\n';return 1;}}
