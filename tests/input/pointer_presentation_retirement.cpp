// Producer/source admission is an explicit boundary in this fixture. Seed
// already admitted records, then run the real coordinator, bridges and mailbox.
// No retail data, source authenticity claim, renderer or input polling.
#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <memory>
#define private public
#include "at1_dialogue_pointer.hpp"
#include "at1_recipe_pointer.hpp"
#include "at1_items_pointer.hpp"
#include "at1_shop_pointer.hpp"
#undef private
/*COORDINATOR_DEPENDENCIES*/
#include "desktop_pointer.hpp"
#include "ps2/system.hpp"
#include "ps2/memory.hpp"
#include "ps2/cpu.hpp"
#include <cassert>
#include <cstdio>
#define private public
#include "at1_desktop_pointer.hpp"
#undef private

namespace ps2 {
std::uint64_t frame_count(){return 12;}
std::uint64_t frames_run(){return 12;}
Options g_options;
Cpu g_cpu;
bool g_watch_on=false;
alignas(16) std::uint8_t g_ram[kRamSize];
}
using namespace ps2::at1_desktop_pointer;
using Record=Coordinator::Submitted;
struct Fixture {
    desktop_input::PointerBridge transport;
    ps2::at1_pointer::Runtime choice{transport};
    ps2::at1_dialogue_pointer::Bridge dialogue;
    Coordinator coordinator{transport,choice,dialogue};
    Fixture(Owner owner) {
        transport.publish_environment({true,true,false,1});
        coordinator.owner_=owner;coordinator.epoch_=1;coordinator.frame_=12;
        coordinator.environment_=at1::input::InteractionEnvironment::capture(true,false,1);
        dialogue.attach(&transport);
    }
    void submit(std::uint64_t frame,bool valid=true) {
        Record record{};record.frame=frame;record.epoch=1;
        record.owner=coordinator.owner_;record.valid=valid;
        assert(coordinator.presentation_.submit(record));
    }
};
int main() {
    const Owner owners[]{Owner::main_menu,Owner::choice,Owner::dialogue,Owner::pc_page,
        Owner::items,Owner::items_target,Owner::items_confirmation,Owner::recipe,Owner::shop,
        Owner::battle,Owner::title,Owner::title_extra,Owner::save_slots,Owner::equipment,
        Owner::music_hall,Owner::movie_theater,Owner::gallery,Owner::grathnode,Owner::reyvateil};
    for(const auto owner:owners) {
        auto owned=std::make_unique<Fixture>(owner);auto &f=*owned;auto &co=f.coordinator;
        // Source T+1 can be submitted before supersession of T is consumed.
        // A failed T must retire its old input proof but leave T+1 ACK-able.
        co.collected_valid_=true;co.collected_.frame=13;
        co.equipment_collected_frame_=13;
        co.recipe_collected_valid_=co.items_collected_valid_=co.battle_collected_valid_=true;
        f.transport.publish({desktop_input::SurfaceKind::menu,99,11,false,true});
        desktop_input::keyboard_navigation().publish(11,1);
        f.submit(11);f.submit(12);
        assert(co.on_frame_presented(11,false));co.flush({});
        assert(!f.transport.click(12,100,100,false).owned);
        assert(!desktop_input::keyboard_navigation().active(12,f.transport.environment()));
        assert(co.collected_valid_ && co.collected_.frame==13 && co.equipment_collected_frame_==13);
        assert(co.recipe_collected_valid_ && co.items_collected_valid_ && co.battle_collected_valid_);
        assert(co.on_frame_presented(12,true));
        const auto ready=co.presentation_.drain_acknowledged();
        assert(ready[0].frame==12 && ready[0].success);
    }
    for(const bool stale:{false,true}) {
        auto owned=std::make_unique<Fixture>(Owner::main_menu);auto &f=*owned;auto &co=f.coordinator;
        f.submit(stale?9:11,stale);f.submit(12);
        assert(co.on_frame_presented(stale?9:11,true));co.flush({});
        assert(co.on_frame_presented(12,true)); // invalid/stale image cannot erase newer proof either
    }
    {
        auto owned=std::make_unique<Fixture>(Owner::main_menu);auto &f=*owned;auto &co=f.coordinator;
        co.menu_depth_=1;co.menus_[0].binding.generation=7;
        Record old{},next{};old.frame=11;next.frame=12;
        old.epoch=next.epoch=1;old.owner=next.owner=Owner::main_menu;old.valid=next.valid=true;
        next.menu.binding=co.menus_[0].binding;next.menu.frame=12;
        // Reuse the first physical slot for the newer image. The failed ACK
        // must be retired before the successful ACK publishes its surface.
        f.submit(9,false);
        assert(co.presentation_.submit(old));
        assert(co.on_frame_presented(9,false));co.flush({});
        assert(co.presentation_.submit(next));
        assert(co.on_frame_presented(11,false));
        assert(co.on_frame_presented(12,true));co.flush({});
        assert(co.presented_valid_ && co.presented_.frame==12);
        assert(desktop_input::keyboard_navigation().active(12,f.transport.environment()));
        assert(f.transport.click(12,100,100,false).owned);
        desktop_input::PointerCommand command;
        assert(f.transport.take(12,co.menu_surface_,command));
        assert(command.presented_frame==12);
        // Actual owner transitions still revoke all pending submissions.
        f.submit(13);co.revoke();assert(!co.on_frame_presented(13,true));
        assert(!f.transport.click(13,100,100,false).owned);
    }
    {
        auto owned=std::make_unique<Fixture>(Owner::dialogue);auto &f=*owned;auto &bridge=f.dialogue;
        bridge.presented_valid_=bridge.staged_valid_=bridge.pending_valid_=true;
        bridge.presented_.frame=11;bridge.staged_.frame=bridge.pending_.frame=13;
        f.transport.publish({desktop_input::SurfaceKind::menu,99,11,false,false});
        bridge.revoke_presented();
        assert(!bridge.presented() && bridge.completed() && bridge.completed()->frame==13);
        assert(bridge.staged_valid_ && bridge.staged_.frame==13);
        bridge.deactivate();assert(!bridge.completed() && !bridge.staged_valid_);
    }
    {
        auto owned=std::make_unique<Fixture>(Owner::recipe);auto &f=*owned;auto &co=f.coordinator;auto &bridge=co.recipe_;
        bridge.supported_=true;bridge.live_.owner=0x1000;bridge.live_.generation=7;bridge.live_.active=true;
        assert(bridge.begin_draw(bridge.live_,13,{0,0,65536,65536,1}));
        bridge.armed_row_=bridge.pending_row_=0;
        Record next{};next.frame=12;next.epoch=1;next.owner=Owner::recipe;next.valid=true;
        next.recipe.binding=bridge.binding();next.recipe.frame=12;
        f.submit(11);assert(co.presentation_.submit(next));
        assert(co.on_frame_presented(11,false));assert(co.on_frame_presented(12,true));
        // The next EE boundary can drain the ACK after begin_draw for T+2.
        co.flush({});
        assert(co.recipe_presented_valid_ && co.recipe_presented_.frame==12);
        assert(bridge.drawing_ && bridge.staged_.frame==13);
        assert(bridge.armed_row_==-1 && bridge.pending_row_==-1);
        co.revoke();assert(!bridge.drawing_); // owner loss still aborts capture
    }
    {
        auto owned=std::make_unique<Fixture>(Owner::items);auto &f=*owned;auto &co=f.coordinator;auto &bridge=co.items_;
        bridge.supported_=true;bridge.live_.owner=0x1000;bridge.live_.generation=7;bridge.live_.active=true;
        assert(bridge.begin_draw(bridge.live_,13,{0,0,65536,65536,1}));
        bridge.armed_row_=bridge.pending_row_=0;
        Record next{};next.frame=12;next.epoch=1;next.owner=Owner::items;next.valid=true;
        next.viewport_matches=false; // a real fallback invalidates old hits, not the new draw
        assert(co.presentation_.submit(next));assert(co.on_frame_presented(12,true));co.flush({});
        assert(bridge.drawing_ && bridge.staged_.frame==13);
        assert(bridge.armed_row_==-1 && bridge.pending_row_==-1);
        co.revoke();assert(!bridge.drawing_);
    }
    {
        auto owned=std::make_unique<Fixture>(Owner::shop);auto &f=*owned;auto &co=f.coordinator;auto &bridge=co.shop_;
        bridge.supported_=true;bridge.live_.owner=0x1000;bridge.live_.generation=7;bridge.live_.active=true;
        assert(bridge.begin_draw(bridge.live_,13,{0,0,65536,65536,1}));
        bridge.armed_row_=bridge.pending_row_=0;
        co.shop_presented_valid_=true;
        Record next{};next.frame=12;next.epoch=1;next.owner=Owner::shop;next.valid=true;
        assert(co.presentation_.submit(next));assert(co.on_frame_presented(12,true));co.flush({});
        assert(!co.shop_presented_valid_);
        assert(bridge.drawing_ && bridge.staged_.frame==13);
        assert(bridge.armed_row_==-1 && bridge.pending_row_==-1);
        co.revoke();assert(!bridge.drawing_);
    }
    std::puts("pointer presentation retirement PASS: skipped/invalid/stale image, future draw, successor ACK, owner transition");
}
