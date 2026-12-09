#pragma once
// Pinned source adapter descriptors, NOT a native UI/input API.
// These values do not authorize a frame or action; all admission stays in the adapter.
#include "at1_ui_owner.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <span>
namespace at1::source_ui {
using ps2::at1_desktop_pointer::Owner;
struct NativeMenuStage { std::uint32_t initialize, update; };
template<class ReadWord>
bool title_object(unsigned object,ReadWord word) {
    constexpr std::array<unsigned,4> callbacks{0x2d333c,0x2d3448,0,0x2d3504};
    constexpr NativeMenuStage stages[]={{0x2d379c,0x2d37f4},{0x2d3834,0x2d3868},
                                        {0x2d3940,0x2d395c},{0x2d3a00,0x2d3bec}};
    if (word(object+8)!=object || word(object+28)!=callbacks.size() ||
        word(object+1032)!=1) return false;
    for (unsigned i=0;i<callbacks.size();++i)
        if (word(object+12+4*i)!=callbacks[i] || word(object+32+4*i)!=stages[i].initialize ||
            word(object+432+4*i)!=stages[i].update) return false;
    return true;
}

struct NativeMenuDraw {
    std::uint32_t complete_pc;
    unsigned reference_register, stack_bytes, saved_return;
    std::uint32_t fixed_reference{}; // zero selects the live source object
};
struct NativeMenuSpec {
    Owner owner;
    unsigned object_bytes;
    std::array<std::uint32_t,4> callbacks; // initialize, destroy, tick, draw
    std::span<const NativeMenuStage> stages;
    NativeMenuDraw draw;
};
inline constexpr NativeMenuStage equipment_stages[] = {
    {0x30dde8,0x30e0b4}, {0x30e284,0x30e668}, {0x30e9b8,0x30ebd8}, {0x30f188,0x30f31c},
    {0x30f5f4,0x30f870}, {0x30fc38,0x30fcbc}, {0x310094,0x3101bc}, {0x310340,0x310408},
};
inline constexpr NativeMenuStage status_stages[] = {
    {0x2c2afc,0x2c2c30}, {0x2c2d98,0x2c31a0}, {0x2c3240,0x2c3580},
    {0x2c369c,0x2c3894}, {0x2c39fc,0x2c3be0},
};
inline constexpr NativeMenuStage cards_stages[] = {
    {0x2c65c0,0x2c666c}, {0x2c66e4,0x2c67a0}, {0x2c68c4,0x2c6974},
    {0x2c69fc,0x2c6aac}, {0x2c6b34,0x2c6be4},
};
inline constexpr NativeMenuStage shop_stages[] = {
    {0x2dbd78,0x2dbe68}, {0x2dbeb4,0x2dbfd0}, {0x2dc058,0x2dc184},
    {0x2dc1b0,0x2dc1f0}, {0x2dc290,0x2dc298}, {0x2dc2bc,0x2dc534},
    {0x2dc5a8,0x2dc5e8}, {0x2dc650,0x2dc770}, {0x2dc810,0x2dc908},
    {0x2dc9f8,0x2dcc08}, {0x2dcc7c,0x2dcc9c}, {0x2dcd3c,0x2dcd44},
    {0x2dcd68,0x2dcee8}, {0x2dcf5c,0x2dcf9c}, {0x2dd004,0x2dd124},
    {0x2dd1c4,0x2dd2bc}, {0x2dd340,0x2dd460},
};
inline constexpr NativeMenuStage formation_stages[] = {
    {0x2c842c,0x2c8468}, {0x2c866c,0x2c86c0}, {0x2c87f8,0x2c8848}, {0x2c8910,0x2c8a0c},
};
inline constexpr NativeMenuStage song_magic_stages[] = {{0x2ca980,0x2caaa0}};
inline constexpr NativeMenuStage help_stages[] = {{0x2cce10,0x2ccecc},{0x2ccf7c,0x2cd160}};
inline constexpr NativeMenuStage install_stages[] = {{0x310cc4,0x310e6c},{0x311290,0x3113c4},{0x31164c,0x3116f8},{0x311a08,0x311c18},{0x311fe0,0x3120a4},{0x312138,0x312290}};
inline constexpr NativeMenuSpec native_menu_specs[] = {
    {Owner::install,171248,{0x310754,0x3109f8,0x310a70,0x310a8c},install_stages,{0x310bb0,17,32,16}},
    {Owner::help,9840,{0x2ccad0,0x2ccbec,0x2ccc00,0x2ccc08},help_stages,{0x2ccdfc,16,32,16}},
    {Owner::song_magic,15520,{0x2ca6f8,0x2ca7a8,0,0x2ca7ec},song_magic_stages,{0x2ca870,17,32,16}},
    {Owner::formation,89984,{0x2c81e4,0x2c82b0,0,0x2c82d8},formation_stages,{0x2c8380,16,32,16}},
    {Owner::equipment,100368,{0x30d89c,0x30daa8,0x30daf4,0x30dafc},equipment_stages,{0x30dc90,17,32,24}},
    {Owner::status,87152,{0x2c24d8,0x2c2714,0x2c2730,0x2c2784},status_stages,{0x2c2a5c,18,64,40}},
    {Owner::cards,32704,{0x2c63d0,0x2c64d8,0,0x2c6500},cards_stages,{0x2c65ac,16,32,16}},
    {Owner::shop,73584,{0x2dbaf0,0x2dbb7c,0x2dbba0,0x2dbba8},shop_stages,{0x2dbd68,17,32,16,0xade9c0}},
};
inline constexpr const NativeMenuSpec *native_menu_spec(Owner owner) {
    const auto found=std::find_if(std::begin(native_menu_specs),std::end(native_menu_specs),
        [owner](const auto &spec){return spec.owner==owner;});
    return found==std::end(native_menu_specs)?nullptr:found;
}
// Draw begin is the registered source callback, so it cannot drift from the
// callback-table check in keyboard_menu_binding. Completion carries the source
// epilogue's register/stack layout; neither row grants an input lease by itself.
inline constexpr const NativeMenuSpec *native_menu_draw_spec(std::uint32_t pc) {
    for(const auto &spec:native_menu_specs)
        if(pc==spec.callbacks[3] || pc==spec.draw.complete_pc)return &spec;
    return nullptr;
}
static_assert([] {
    for(std::size_t i=0;i<std::size(native_menu_specs);++i) {
        const auto &a=native_menu_specs[i];
        if(!a.callbacks[3] || !a.draw.complete_pc || a.callbacks[3]==a.draw.complete_pc || a.draw.reference_register>=32)return false;
        for(std::size_t j=0;j<i;++j) {
            const auto &b=native_menu_specs[j];
            if(a.owner==b.owner || a.callbacks[3]==b.callbacks[3] || a.draw.complete_pc==b.draw.complete_pc ||
               a.callbacks[3]==b.draw.complete_pc || a.draw.complete_pc==b.callbacks[3])return false;
        }
    }
    return true;
}(), "native menu owners and draw sites must be unique");

}
