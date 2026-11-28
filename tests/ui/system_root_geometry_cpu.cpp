// Synthetic admitted System packets exercise the production source observers.
// No retail ELF/AOT, live game, font, GPU or presentation claim.
#include "../../native/at1_system_menu.cpp"
#include <iostream>
#include <source_location>

namespace ps2 {
std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};
bool g_watch_on = false;
std::uint32_t g_watch_base = 0, g_watch_end = 0;
std::uint64_t frame_count() { return 10; }
}
namespace page = ps2::at1_system_menu;
namespace coords = at1::ui_coordinates::source;
namespace {
unsigned checks = 0;
void check(bool ok, std::source_location at = std::source_location::current()) {
    ++checks;
    if (!ok) throw std::runtime_error("root geometry check at line " + std::to_string(at.line()));
}
constexpr std::uint32_t owner=0x10000, sprite=0x14000, context=0x16000,
    stack=0x17000, packet=0x18000;
page::PageBinding binding() {
    page::PageBinding b{};
    b.owner_bytes=256; b.wrapper_return_offset=8; b.wrapper_caller=0x11715c;
    b.global_pointer=0x123400; b.widget_bytes=48; b.root_meter_layout={100,10,7,82,100,10,7,82};
    ps2::store(b.root_meter_widgets.data(),sprite);
    ps2::store<std::uint16_t>(b.root_meter_widgets.data()+12,11);
    for(unsigned i=0;i<180;++i)b.root_meter_sprites[i]=std::uint8_t(i*29+7);
    return b;
}
ps2::Cpu prepare(const page::PageBinding &b, std::uint32_t address) {
    const auto h=owner+b.owner_bytes;
    page::write(owner,h+page::root_offset);
    page::write<std::uint64_t>(owner+b.wrapper_return_offset,b.wrapper_caller);
    page::write(h,page::magic); page::write(h+4,owner); page::write(h+8,h+page::extra_bytes);
    page::write(h+12,1u); page::write<std::uint64_t>(h+40,b.wrapper_caller);
    std::copy_n(b.root_meter_widgets.begin(),48,ps2::g_ram+h+page::root_offset);
    std::copy_n(b.root_meter_sprites.begin(),180,ps2::g_ram+sprite);
    page::write<std::uint64_t>(stack+96,0x120d88);
    page::write<std::uint64_t>(stack+328,0x11715c);
    page::write(context,address+80); page::write<std::int32_t>(context+100,0);
    page::root_draw={};
    page::root_draw.snapshot.owner=owner; page::root_draw.snapshot.header=h;
    page::root_draw.snapshot.frame=11; page::root_draw.context=context;
    page::root_draw.stack=stack+2560; page::root_draw.widget=h+page::root_offset;
    page::root_draw.slot=18;
    ps2::Cpu c{};
    c.r[12].d[0]=address; c.r[16].d[0]=context; c.r[17].d[0]=sprite+80;
    c.r[28].d[0]=b.global_pointer; c.r[29].d[0]=stack;
    return c;
}
void emit(std::uint32_t address, const std::array<int,4> &r, unsigned alpha=128) {
    auto *p=address>=ps2::kScratchpadBase ? ps2::g_spr+(address-ps2::kScratchpadBase) : ps2::g_ram+address;
    std::fill_n(p,80,0);
    const auto put=[&](unsigned off,std::uint64_t value){ps2::store(p+off,value);};
    put(0,0x8400000000008001ull); put(8,0xf5353160ull); put(16,342); put(24,0x12345678);
    put(32,std::uint64_t(alpha)<<24);
    put(48,std::uint64_t(r[0]+1728*16)|(std::uint64_t(r[1]+1824*16)<<16));
    put(64,std::uint64_t(r[2]+1728*16)|(std::uint64_t(r[3]+1824*16)<<16));
}
void observe(ps2::Cpu &c,const page::PageBinding &b) {
    const auto cpu=c;
    std::array<std::uint8_t,0x9000> before{};
    std::copy_n(ps2::g_ram+owner,before.size(),before.begin());
    std::array<std::uint8_t,ps2::kScratchpadSize> scratch{};
    std::copy_n(ps2::g_spr,scratch.size(),scratch.begin());
    page::observe_root_meter(c,b);
    check(std::memcmp(&cpu,&c,sizeof c)==0);
    check(std::equal(before.begin(),before.end(),ps2::g_ram+owner));
    check(std::equal(scratch.begin(),scratch.end(),ps2::g_spr));
}
}
int main() try {
    const auto b=binding();
    for(const auto address:{packet,ps2::kScratchpadBase+32})for(int residue=0;residue<4;++residue) {
        auto c=prepare(b,address);
        const std::array raw{200*16+residue,100*16+3,300*16+residue,110*16+3};
        emit(address,raw); observe(c,b);
        const auto original=page::root_draw.snapshot.original[18];
        check(original.shown && original.tex0==0x12345678);
        check(original.bounds16==std::array{raw[0]+7*16,raw[1],raw[0]+89*16,raw[3]});
        check(original.bounds64==std::array<int,4>{});
        for(const bool wide:{false,true}) {
            const auto displayed=page::root_display_target(original,wide);
            const auto &r=original.bounds16;
            check(displayed.bounds16==r && displayed.source==original.source && displayed.tex0==original.tex0);
            check(displayed.bounds64==std::array{wide?3*r[0]+5120:4*r[0],4*r[1],wide?3*r[2]+5120:4*r[2],4*r[3]});
            // Re-publication always starts from source bounds; it cannot apply
            // the native affine a second time to a previous displayed image.
            check(page::root_display_target(displayed,wide)==displayed);
            check(page::root_display_target(displayed,!wide)==page::root_display_target(original,!wide));
            const auto n=coords::normalized_bounds(displayed.bounds64,64);
            check(coords::normalized_hit(n[0],n[1],displayed.bounds64,64));
            check(coords::normalized_hit(n[2]-1,n[3]-1,displayed.bounds64,64));
            check(!coords::normalized_hit(n[2],n[1],displayed.bounds64,64));
            check(!coords::normalized_hit(n[0],n[3],displayed.bounds64,64));
        }
        check(page::root_draw.snapshot.original[18]==original);
    }
    // Original source-width admission happens before the display width shrinks
    // to 75 pixels. Animated packets, hidden alpha and stale source stay closed.
    for(unsigned fault=0;fault<6;++fault) {
        auto c=prepare(b,packet);
        emit(packet,{3201,1603,4801,1763},fault==1?127:128);
        if(fault==0)emit(packet,{3201,1603,4785,1763});
        if(fault==2)ps2::g_ram[sprite+179]^=1;
        if(fault==3)page::write(context,packet+64);
        if(fault==4)page::root_draw.snapshot.frame=10;
        if(fault==5)ps2::g_watch_on=true;
        observe(c,b); ps2::g_watch_on=false;
        check(!page::root_draw.snapshot.original[18].shown);
        check(!page::root_display_target(page::root_draw.snapshot.original[18],true).shown);
    }
    std::cout << "PASS source meter admission and exact native fixed64 pointer geometry; " << checks << " checks; NO GAME\n";
} catch(const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
