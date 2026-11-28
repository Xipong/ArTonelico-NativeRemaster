// Actual original AOT decoder/flush/wrapper/epilogue + production v2 provider.
// Parent frame records are source-certified fixtures, not execution of whole menu.
#include "ps2/cpu.hpp"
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
namespace at1_name_text { bool observe(Cpu &, std::uint32_t) { return false; } }
}
#include "texture_label_consumers.hpp"
namespace {
using namespace ps2;
constexpr unsigned context=0x1600000, stack=0x1f00000, owner=0x1500064;
unsigned original=0, submitted=0, flushes=0, index=19;
bool reject=false, ram_packets=false;
std::uint32_t tint=0x80808080;
at1::native_ui::Canvas last;
void check(bool ok,const char *message) { if (!ok) throw std::runtime_error(message); }
bool sink(const at1::native_ui::Canvas &canvas) {
    check(at1::native_ui::valid(canvas),"dense canvas bounds");
    check(canvas.raster_scale==4 && canvas.rgba.size()==154*32*16,"not real dense glyph output");
    check(canvas.x==53 && canvas.y==19 && canvas.width==154 && canvas.height==32,"title parent geometry");
    check(ld32(context+48)==0 && flushes,"caption overtook original flush");
    for (auto p:canvas.rgba) check((p>>24)<=128,"raw opacity exceeded128");
    last=canvas;
    if (reject) return false;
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
    const auto packet=ram_packets ? 0x1700000u : 0x70000000u;
    st32(context,packet+16); st32(context+4,packet); st32(context+48,1); st32(context+64,0); st32(context+100,0);
    st32(0xa7ea70-32408,packet); st32(0xa7ea70-32404,ram_packets ? 0x1701000 : 0x70002000);
    st32(0xa7ea70-32400,0x1708000); st32(0xa7ea70-32396,0x1709000);
    st32(0xa7a778,tint); st32(0xc265dc,tint>>24);
    Cpu c{}; c.budget=variant=="budget" ? -1 : 100000;
    c.r[4].d[0]=context; c.r[5].d[0]=widget;
    c.r[6].d[0]=1728*16; c.r[7].d[0]=1824*16;
    c.r[28].d[0]=variant=="gp" ? 0xa7ea60 : 0xa7ea70;
    c.r[29].d[0]=stack; c.r[31].d[0]=0x1163f4;
    if (variant=="secondary") st32(owner+108,(20u<<16)|208u);
    if (variant=="source") g_ram[0x411d94]^=1;
    if (variant=="resident") g_ram[0x2bfb44]^=1;
    const auto table=std::vector<std::uint8_t>(g_ram+0x411c18,g_ram+0x411c18+400);
    gen::unit_0005(c,148,0);
    check(c.pc==0x1163f4 && c.r[29].d[0]==stack,"original frame/continuation lost");
    check(std::equal(table.begin(),table.end(),g_ram+0x411c18),"sprite table mutated");
    check(ld32(0xa7a778)==tint,"fade/tint mutated");
    if (variant=="source") g_ram[0x411d94]^=1;
    if (variant=="resident") g_ram[0x2bfb44]^=1;
    st32(widget+12,1);
}
}
namespace gen {
void fixture_external(Cpu &c,unsigned unit,unsigned entry,unsigned) {
    if (unit==5 && entry==24) { check(c.r[4].d[0]==context,"SDK clobbered original a0"); ++original; }
    else if (unit==0x8f && (entry==253 || entry==132 || entry==239)) {
        if (entry==239) ++flushes;
        c.r[4].d[0]=0xfee00000;
    } else if (unit!=0x8b || entry!=123) throw std::runtime_error("foreign original boundary");
    c.pc=c.r[31].w[0];
}
void dispatch(Cpu &c,unsigned,unsigned depth) {
    if (c.pc==0x118b58) { unit_0006(c,43,depth); return; }
    throw std::runtime_error("foreign dispatch");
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
            const bool enabled=ps2::at1_texture_labels::draw_contract_verified && (mode=="enabled" || mode=="edited");
            check(submitted==unsigned(enabled) && original==unsigned(!enabled),"provider/opt-in outcome");
            const auto prepared=ps2::at1_texture_labels::counters().prepared;
            if (enabled) {
                check(ps2::at1_texture_labels::state_requires_cold_boot(),"missing cold guard");
                check(!ps2::at1_texture_labels::install_font(nullptr,24),"post-boot font install");
                ram_packets=true; run(19); ram_packets=false;
                check(submitted==2 && original==0,"RAM packet route");
                const auto opaque=last.rgba; tint=0x40808080; run(19); tint=0x80808080;
                check(last.rgba.size()==opaque.size(),"dense fade size");
                for (std::size_t i=0;i<opaque.size();++i) check((last.rgba[i]>>24)==(opaque[i]>>24)/2,"dense fade alpha");
                unsigned expected=0;
                for (const auto &v:{"copy","kind0","caller","wrapper","owner","secondary","source","resident"}) {
                    run(19,v); ++expected; check(original==expected && submitted==3,"foreign parent/source replaced");
                }
                reject=true; run(19); reject=false; ++expected;
                run(13); ++expected;
                ps2::g_watch_on=true; run(19); ps2::g_watch_on=false; ++expected;
                check(original==expected && submitted==3,"renderer/unknown/watch fallback");
                check(prepared>0 && ps2::at1_texture_labels::counters().prepared==prepared,"draw rerasterized immutable effects");
                check(ps2::at1_texture_labels::counters().font_glyphs>=161,"embedded provider missing");
            } else check(!ps2::at1_texture_labels::state_requires_cold_boot() || mode=="overflow","corrupt cold state");
            std::cout<<'{';
        }
        std::cout<<"\"original_sprites\":"<<original<<",\"native_submissions\":"<<submitted<<",\"actual_original_flushes\":"<<flushes<<",\"prepared_labels\":"<<ps2::at1_texture_labels::counters().prepared<<",\"font_glyphs\":"<<ps2::at1_texture_labels::counters().font_glyphs<<",\"game_launched\":false}\n";
    } catch (const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
}
