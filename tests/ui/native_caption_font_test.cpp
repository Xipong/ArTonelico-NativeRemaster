// Production dense font provider consumes completed native source values.
// Parent frames are explicit fixtures; actual AOT execution has its own oracle.
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/mmi.hpp"
#include "ps2/os.hpp"
#include "at1_texture_labels.hpp"
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>
namespace ps2 {
std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on = false;
std::uint32_t g_watch_base{}, g_watch_end{};
void watch_hit(std::uint32_t, std::uint32_t, const char *) { throw std::runtime_error("watch"); }
std::uint8_t slow_ld8(std::uint32_t) { throw std::runtime_error("MMIO"); }
std::uint16_t slow_ld16(std::uint32_t) { throw std::runtime_error("MMIO"); }
std::uint32_t slow_ld32(std::uint32_t) { throw std::runtime_error("MMIO"); }
std::uint64_t slow_ld64(std::uint32_t) { throw std::runtime_error("MMIO"); }
void slow_st8(std::uint32_t, std::uint8_t) { throw std::runtime_error("MMIO"); }
void slow_st16(std::uint32_t, std::uint16_t) { throw std::runtime_error("MMIO"); }
void slow_st32(std::uint32_t, std::uint32_t) { throw std::runtime_error("MMIO"); }
void slow_st64(std::uint32_t, std::uint64_t) { throw std::runtime_error("MMIO"); }
}
#include "caption_source_binding.hpp"
namespace {
using namespace ps2;
constexpr unsigned context=0x1600000, stack=0x1f00000, owner=0x1500064;
unsigned original=0, submitted=0, index=19;

std::uint32_t tint=0x80808080;
at1::native_ui::Canvas last;
void check(bool ok,const char *message) { if (!ok) throw std::runtime_error(message); }
bool sink(const at1::native_ui::Canvas &canvas) {
    check(at1::native_ui::valid(canvas),"dense canvas bounds");
    check(canvas.raster_scale==4 && canvas.rgba.size()==154*32*16,"not real dense glyph output");
    check(canvas.x==53 && canvas.y==19 && canvas.width==154 && canvas.height==32,"title parent geometry");
    check(ld32(context+48)==123,"native caption changed unrelated source state");
    for (auto p:canvas.rgba) check((p>>24)<=128,"raw opacity exceeded128");
    last=canvas;
    ++submitted;
    const auto destination=os::env("AT1_CAPTION_CAPTURE_DIR");
    if (!destination.empty()) {
        std::ofstream file(os::path(destination)/(std::to_string(index)+".rgba"),std::ios::binary);
        file.write(reinterpret_cast<const char*>(canvas.rgba.data()),std::streamsize(canvas.rgba.size()*4));
        check(bool(file),"capture write");
    }
    return true;
}
void run(unsigned selected,const std::string &variant={}) {
    index=selected;
    unsigned widget=0x419760;
    if (variant=="copy") { widget=0x1510000; std::memcpy(g_ram+widget,g_ram+0x419760,48); }
    st16(widget+8,std::uint16_t(selected));
    st32(widget+12,variant=="kind0" ? 0 : 1);
    st32(owner-100,0x418170); st32(owner,widget); st32(owner+8,0); st32(owner+96,1);
    st32(owner+100,0x426c90); st32(owner+108,(20u<<16)|209u);
    st64(stack,owner); st64(stack+32,0x11907c); st64(stack+48,0x11e4e8);
    st64(stack+64,owner); st64(stack+80,variant=="wrapper" ? 0x2bfb88 : 0x11e430);
    st64(stack+96,variant=="owner" ? owner+100 : owner);
    st64(stack+112,variant=="caller" ? 0x2bfb60 : 0x2bfb88);
    st32(context+48,123);st32(context+100,0);
    st64(0xa7a778,std::uint64_t(tint)|(std::uint64_t(0x3f800000)<<32));st32(0xc265dc,tint>>24);
    st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);
    constexpr unsigned source_stack=stack-2320;
    const auto sprite=ld32(widget)+selected*20;
    st64(source_stack+40,widget);st64(source_stack+48,0x114a70);st64(source_stack+80,0x118b90);
    st64(source_stack+96+2216,0x1163f4);
    Cpu c{};c.budget=100000;
    c.r[16].d[0]=context;c.r[17].d[0]=sprite;c.r[23].d[0]=context;
    c.r[22].d[0]=1728*16;c.r[30].d[0]=1824*16;
    c.r[28].d[0]=variant=="gp"?0xa7ea60:0xa7ea70;
    c.r[29].d[0]=source_stack;c.r[31].d[0]=0x114a70;
    screen_source::Draw draw;draw.count=2;draw.textured=draw.blend=true;
    draw.texture.image={0xadeae0u+unsigned(ld16(sprite))*320u,0,0};
    const auto width=ld16(sprite+10),height=ld16(sprite+12);
    const auto x=(1728+130-(variant=="kind0"?0:width/2))*16u,y=(1824+19)*16u;
    draw.vertices[0]={x,y,1,tint,unsigned(ld16(sprite+2))*16u+8u,unsigned(ld16(sprite+4))*16u+8u};
    draw.vertices[1]={x+width*16u,y+height*16u,1,tint,unsigned(ld16(sprite+6)+1)*16u+8u,unsigned(ld16(sprite+8)+1)*16u+8u};
    if (variant=="secondary") st32(owner+108,(20u<<16)|208u);
    if (variant=="source") g_ram[0x411d94]^=1;
    if (variant=="resident") g_ram[0x2bfb44]^=1;
    const auto table=std::vector<std::uint8_t>(g_ram+0x411c18,g_ram+0x411c18+400);
    const auto before=c;
    if(at1_texture_labels::draw_source(c,at1_texture_label_binding,draw)) {
        check(draw.canvas.has_value(),"caption lost prepared native canvas");sink(*draw.canvas);
    } else ++original;
    check(!std::memcmp(&before,&c,sizeof c),"native caption changed source continuation");
    check(std::equal(table.begin(),table.end(),g_ram+0x411c18),"sprite table mutated");
    check(ld32(0xa7a778)==tint,"fade/tint mutated");
    if (variant=="source") g_ram[0x411d94]^=1;
    if (variant=="resident") g_ram[0x2bfb44]^=1;
    st32(widget+12,1);
}
}
int main(int argc,char **argv) {
    try {
        check(argc==3,"ELF/mode required");
        std::ifstream f(argv[1],std::ios::binary); std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(f)),{});
        check(elf.size()>4096,"ELF missing"); std::memcpy(ps2::g_ram+0x100000,elf.data()+4096,elf.size()-4096);
        at1::native_ui::install(sink,nullptr); // no GDI/System/font callback at all
        const std::string mode=argv[2];
        if (mode=="all") {
            constexpr unsigned ids[]={0,1,2,4,6,8,9,10,11,12,19};
            std::cout<<"{\"rows\":[";
            bool comma=false;
            for (auto id:ids) {
                const auto before=submitted; run(id);
                if (comma) std::cout<<',';
                comma=true; std::cout<<"{\"index\":"<<id<<",\"submitted\":"<<(submitted-before)<<'}';
            }
            std::cout<<"],";
        } else {
            run(19);
            const bool enabled=(mode=="enabled" || mode=="edited");
            check(submitted==unsigned(enabled) && original==unsigned(!enabled),"provider/opt-in outcome");
            const auto prepared=ps2::at1_texture_labels::counters().prepared;
            if (enabled) {
                check(ps2::at1_texture_labels::state_requires_cold_boot(),"missing cold guard");
                check(!ps2::at1_texture_labels::install_font(nullptr,24),"post-boot font install");
                run(19);
                check(submitted==2 && original==0,"repeated native source values");
                const auto opaque=last.rgba; tint=0x40808080; run(19); tint=0x80808080;
                check(last.rgba.size()==opaque.size(),"dense fade size");
                for (std::size_t i=0;i<opaque.size();++i) check((last.rgba[i]>>24)==(opaque[i]>>24)/2,"dense fade alpha");
                unsigned expected=0;
                for (const auto &v:{"copy","kind0","caller","wrapper","owner","secondary","source","resident"}) {
                    run(19,v); ++expected; check(original==expected && submitted==3,"foreign parent/source replaced");
                }
                run(13); ++expected;
                ps2::g_watch_on=true; run(19); ps2::g_watch_on=false; ++expected;
                check(original==expected && submitted==3,"unknown/watch caption ownership");
                check(prepared>0 && ps2::at1_texture_labels::counters().prepared==prepared,"draw rerasterized immutable effects");
                check(ps2::at1_texture_labels::counters().font_glyphs>=161,"embedded provider missing");
            } else check(!ps2::at1_texture_labels::state_requires_cold_boot() || mode=="overflow","corrupt cold state");
            std::cout<<'{';
        }
        std::cout<<"\"original_sprites\":"<<original<<",\"native_submissions\":"<<submitted<<",\"prepared_labels\":"<<ps2::at1_texture_labels::counters().prepared<<",\"font_glyphs\":"<<ps2::at1_texture_labels::counters().font_glyphs<<",\"game_launched\":false}\n";
    } catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
}
