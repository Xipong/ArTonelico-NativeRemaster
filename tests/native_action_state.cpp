#include "source_pad_projection.hpp"
#include <cassert>
#include <iostream>
#include <type_traits>

namespace original {
constexpr int kPointerConfirm=1020,kPointerCancel=1021,kInputCount=1024;
using Snapshot=std::bitset<kInputCount>;
bool action_down(const keymap::Config &config,const Snapshot &state,int action) {
    for(int input:config.inputs[action])
        if(input>0 && input<kInputCount && state.test(input))return true;
    return false;
}
std::uint16_t buttons(const keymap::Config &config,const Snapshot &state) {
    constexpr std::uint16_t masks[]={1u<<4,1u<<6,1u<<7,1u<<5,
        0,0,0,0,0,0,0,0,1u<<14,1u<<13,1u<<15,1u<<12,
        1u<<10,1u<<11,1u<<8,1u<<9,1u<<1,1u<<2,1u<<3,1u<<0};
    std::uint16_t result=0;
    for(int i=0;i<=keymap::Select;++i)if(action_down(config,state,i))result|=masks[i];
    if(action_down(config,state,keymap::Rage))result|=(1u<<1)|(1u<<2);
    if(state.test(kPointerConfirm))result|=1u<<13;
    if(state.test(kPointerCancel))result|=1u<<14;
    return result;
}
}
static_assert(std::is_same_v<original::Snapshot,desktop_input::Snapshot>);
static_assert(desktop_input::kPointerConfirm==1020 && desktop_input::kPointerCancel==1021 && desktop_input::kInputCount==1024);
static_assert(keymap::DpadUp==0 && keymap::Cross==12 && keymap::Circle==13 && keymap::Select==23 && keymap::Roll==24 && keymap::Rage==25 && keymap::Help==26 && keymap::Menu==27 && keymap::ActionCount==28);
static_assert(std::is_same_v<decltype(&desktop_input::buttons),decltype(&original::buttons)>);
static_assert(std::is_same_v<decltype(&desktop_input::action_down),decltype(&original::action_down)>);
std::uint64_t cases=0;
void check(const keymap::Config &config,const original::Snapshot &state) {
    const auto actions=desktop_input::resolve_actions(config,state);
    for(int i=0;i<keymap::ActionCount;++i) {
        assert(actions.down.test(i)==original::action_down(config,state,i));
        assert(desktop_input::action_down(config,state,i)==original::action_down(config,state,i));
    }
    assert(actions.pointer_confirm==state.test(1020));assert(actions.pointer_cancel==state.test(1021));
    assert(desktop_input::project_source_pad(actions)==original::buttons(config,state));
    assert(desktop_input::buttons(config,state)==original::buttons(config,state));++cases;
}
int main() {
    for(int action=0;action<keymap::ActionCount;++action) for(int input=0;input<1024;++input) {
        keymap::Config config;config.inputs[action]={-2147483647-1,-1,0,input,input,1024,2147483647};
        original::Snapshot state;state.set(input);check(config,state);
    }
    // All 16 source pad combinations, with independent Rage/confirm/cancel
    // overlays. Stick directions/Roll/Help/Menu remain native actions only.
    keymap::Config config;
    const int selected[]={0,1,2,3,12,13,14,15,16,17,18,19,20,21,22,23};
    for(int i=0;i<16;++i)config.inputs[selected[i]]={i+1};
    config.inputs[keymap::Rage]={17};
    for(unsigned mask=0;mask<65536;++mask) for(unsigned extras=0;extras<8;++extras) {
        original::Snapshot state(mask<<1);state.set(17,extras&1);state.set(1020,extras&2);state.set(1021,extras&4);check(config,state);
    }
    std::uint64_t seed=19;
    auto random=[&](){seed=seed*6364136223846793005ull+1;return unsigned(seed>>32);};
    for(int n=0;n<20000;++n) {
        keymap::Config c;original::Snapshot state;
        for(auto &bindings:c.inputs)for(int j=0;j<4;++j)bindings.push_back(int(random()%1030)-3);
        for(int j=0;j<32;++j)state.set(random()%1024);
        check(c,state);
    }
    std::cout<<"action/projection parity "<<cases<<" cases\n";
}
