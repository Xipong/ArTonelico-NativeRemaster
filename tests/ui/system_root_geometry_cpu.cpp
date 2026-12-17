// Synthetic native System recipe exercises the actual page geometry owner.
// No retail ELF/AOT, live game, font, GPU or presentation claim.
#include "../../native/at1_system_menu.cpp"
#include "../fixtures/system_value_font_boundary.hpp"
#include <iostream>
#include <source_location>

namespace ps2 {
std::uint8_t g_ram[kRamSize]{}, g_spr[kScratchpadSize]{};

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
constexpr std::uint32_t owner=0x10000;
page::PageBinding binding() {
    using namespace at1::system_menu;
    static constexpr std::array<at1::pc_settings::Sprite,9> sprites{{
        {108,0,0,3,3,4,4},{108,4,0,7,3,4,4},{108,8,0,11,3,4,4},
        {108,0,4,3,7,4,4},{108,4,4,7,7,4,4},{108,8,4,11,7,4,4},
        {108,0,8,3,11,4,4},{108,4,8,7,11,4,4},{108,8,8,11,11,4,4}}};
    static constexpr std::array<Element,1> elements{{
        {PaintKind::panel,{196,96,108,18},{207,100,82,10},0,0,9,-1,-1,-1,18}}};
    page::PageBinding b{};b.fade=0x12000;b.root_skin={elements,sprites};return b;
}
page::RootTarget prepare(const page::PageBinding &b,int residue=0,int y=3) {
    ps2::Cpu c{};const auto cpu=c;
    page::PreparedPage prepared{};prepared.model.root=true;prepared.root_skin=b.root_skin;
    page::PointerSnapshot pointer;page::PageScene scene;
    std::array<std::uint8_t,0x9000> before{};
    std::copy_n(ps2::g_ram+owner,before.size(),before.begin());
    std::array<std::uint8_t,ps2::kScratchpadSize> scratch{};
    std::copy_n(ps2::g_spr,scratch.size(),scratch.begin());
    page::SceneScale scale{c.fcr31};
    page::prepare_root_scene(scale,b,prepared,&pointer,1728*16+residue,1824*16+y,scene);
    check(std::memcmp(&cpu,&c,sizeof c)==0);
    check(std::equal(before.begin(),before.end(),ps2::g_ram+owner));
    check(std::equal(scratch.begin(),scratch.end(),ps2::g_spr));
    if(pointer.original[18].shown) {
        const auto &middle=scene.sprites.front().fixed16;
        check(pointer.original[18].bounds16==std::array{middle.x-1728*16+7*16,middle.y-1824*16,
            middle.x-1728*16+89*16,middle.y-1824*16+middle.height});
    }
    return pointer.original[18];
}

}
int main() try {
    const auto b=binding();
    page::write(0x56e288,0x3f800000u);page::write(0x56e28c,0x3f800000u);
    page::write<std::uint8_t>(b.fade,128);page::write(0xa7a778,0x80808080u);
    // Expanding a localized caption must expand that label's action only.
    // Standalone/original/partially translated menus keep their own sprite.
    {
        using namespace at1::system_menu;
        constexpr std::array<at1::pc_settings::Sprite,1> sprite{{{108,0,0,35,13,36,14}}};
        constexpr std::array<Element,2> elements{{
            {PaintKind::sprite,{0,0,0,0},{},123,0,1,-1,-1,-1,0},
            {PaintKind::sprite,{0,38,0,0},{},124,0,1,-1,-1,-1,1}}};
        page::PreparedPage prepared{};prepared.model.root=true;prepared.root_skin={elements,sprite};
        for(bool translated:{false,true}) {
            if(translated)ps2::at1_texture_labels::system_caption_width=+[](std::uint32_t id){return id==123?74u:0u;};
            page::PointerSnapshot pointer;page::PageScene scene;
            page::SceneScale scale{0};
            page::prepare_root_scene(scale,b,prepared,&pointer,1728*16,1824*16,scene);
            check(pointer.original[0].shown && pointer.original[0].bounds16[2]==16*(translated?74:36));
            check(pointer.original[1].shown && pointer.original[1].bounds16[2]==16*36);
        }
        ps2::at1_texture_labels::system_caption_width=nullptr;
    }
    for(int residue=0;residue<4;++residue) {
        const std::array raw{200*16+residue,100*16+3,300*16+residue,110*16+3};
        const auto original=prepare(b,residue);
        check(original.shown);
        check(original.bounds16==std::array{raw[0]+7*16,raw[1],raw[0]+89*16,raw[3]});
        for(const bool wide:{false,true}) {
            const auto displayed=page::root_display_target(original,wide);
            const auto &r=original.bounds16;
            check(displayed.bounds16==r);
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
        check(prepare(b,residue)==original);
    }
    // Scale/fade and clipping are checked against the same authored rectangle
    // used to paint the panel. Neither aspect projection nor a stale guest
    // descriptor can create a second range owner.
    for(unsigned fault=0;fault<5;++fault) {
        page::write(0x56e288,fault==0?0x3f7f0000u:0x3f800000u);
        page::write(0x56e28c,fault==2?0x3f000000u:0x3f800000u);
        page::write<std::uint8_t>(b.fade,fault==1?127:128);
        const auto target=prepare(b,fault==3?-400*16:0,fault==4?400*16:3);
        check(!target.shown && !page::root_display_target(target,true).shown);
    }
    std::cout << "PASS native page meter admission and exact fixed64 pointer geometry; " << checks << " checks; NO GAME\n";
} catch(const std::exception &e) { std::cerr<<e.what()<<'\n'; return 1; }
