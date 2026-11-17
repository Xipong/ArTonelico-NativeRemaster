#include "at1_source_menu_registry.hpp"
#include <cassert>
#include <cstddef>
#include <iostream>
#include <type_traits>
namespace legacy {
using ps2::at1_desktop_pointer::Owner;
#include "menu_registry_legacy.inc"
}
namespace original_identity {
enum class Owner { none, main_menu, choice, dialogue, items, recipe, battle, pc_page, equipment, status, save_slots, shop, cards, items_confirmation, formation, song_magic, items_target, help, install, title, title_extra, music_hall, movie_theater, gallery, grathnode, reyvateil };
}
using ps2::at1_desktop_pointer::Owner;
static_assert(sizeof(Owner)==sizeof(original_identity::Owner));
static_assert(alignof(Owner)==alignof(original_identity::Owner));
static_assert(std::is_same_v<std::underlying_type_t<Owner>, std::underlying_type_t<original_identity::Owner>>);
static_assert(sizeof(at1::source_ui::NativeMenuSpec)==sizeof(legacy::NativeMenuSpec));
static_assert(alignof(at1::source_ui::NativeMenuSpec)==alignof(legacy::NativeMenuSpec));
static_assert(sizeof(at1::source_ui::NativeMenuStage)==sizeof(legacy::NativeMenuStage));
static_assert(static_cast<int>(Owner::none)==static_cast<int>(original_identity::Owner::none));
static_assert(static_cast<int>(Owner::main_menu)==static_cast<int>(original_identity::Owner::main_menu));
static_assert(static_cast<int>(Owner::choice)==static_cast<int>(original_identity::Owner::choice));
static_assert(static_cast<int>(Owner::dialogue)==static_cast<int>(original_identity::Owner::dialogue));
static_assert(static_cast<int>(Owner::items)==static_cast<int>(original_identity::Owner::items));
static_assert(static_cast<int>(Owner::recipe)==static_cast<int>(original_identity::Owner::recipe));
static_assert(static_cast<int>(Owner::battle)==static_cast<int>(original_identity::Owner::battle));
static_assert(static_cast<int>(Owner::pc_page)==static_cast<int>(original_identity::Owner::pc_page));
static_assert(static_cast<int>(Owner::equipment)==static_cast<int>(original_identity::Owner::equipment));
static_assert(static_cast<int>(Owner::status)==static_cast<int>(original_identity::Owner::status));
static_assert(static_cast<int>(Owner::save_slots)==static_cast<int>(original_identity::Owner::save_slots));
static_assert(static_cast<int>(Owner::shop)==static_cast<int>(original_identity::Owner::shop));
static_assert(static_cast<int>(Owner::cards)==static_cast<int>(original_identity::Owner::cards));
static_assert(static_cast<int>(Owner::items_confirmation)==static_cast<int>(original_identity::Owner::items_confirmation));
static_assert(static_cast<int>(Owner::formation)==static_cast<int>(original_identity::Owner::formation));
static_assert(static_cast<int>(Owner::song_magic)==static_cast<int>(original_identity::Owner::song_magic));
static_assert(static_cast<int>(Owner::items_target)==static_cast<int>(original_identity::Owner::items_target));
static_assert(static_cast<int>(Owner::help)==static_cast<int>(original_identity::Owner::help));
static_assert(static_cast<int>(Owner::install)==static_cast<int>(original_identity::Owner::install));
static_assert(static_cast<int>(Owner::title)==static_cast<int>(original_identity::Owner::title));
static_assert(static_cast<int>(Owner::title_extra)==static_cast<int>(original_identity::Owner::title_extra));
static_assert(static_cast<int>(Owner::music_hall)==static_cast<int>(original_identity::Owner::music_hall));
static_assert(static_cast<int>(Owner::movie_theater)==static_cast<int>(original_identity::Owner::movie_theater));
static_assert(static_cast<int>(Owner::gallery)==static_cast<int>(original_identity::Owner::gallery));
static_assert(static_cast<int>(Owner::grathnode)==static_cast<int>(original_identity::Owner::grathnode));
static_assert(static_cast<int>(Owner::reyvateil)==static_cast<int>(original_identity::Owner::reyvateil));
static_assert(offsetof(at1::source_ui::NativeMenuSpec,owner)==offsetof(legacy::NativeMenuSpec,owner));
static_assert(offsetof(at1::source_ui::NativeMenuSpec,object_bytes)==offsetof(legacy::NativeMenuSpec,object_bytes));
static_assert(offsetof(at1::source_ui::NativeMenuSpec,callbacks)==offsetof(legacy::NativeMenuSpec,callbacks));
static_assert(offsetof(at1::source_ui::NativeMenuSpec,stages)==offsetof(legacy::NativeMenuSpec,stages));
int main() {
  unsigned found=0, stages=0;
  for(int i=-2;i<64;++i) {
    auto owner=static_cast<Owner>(i);
    const auto *a=at1::source_ui::native_menu_spec(owner), *again=at1::source_ui::native_menu_spec(owner);
    const auto *b=legacy::native_menu_spec(owner);
    assert(bool(a)==bool(b));assert(a==again);
    if(!a) continue;
    ++found;assert(a->owner==b->owner);assert(a->object_bytes==b->object_bytes);
    assert(a->callbacks==b->callbacks);assert(a->stages.size()==b->stages.size());
    for(std::size_t j=0;j<a->stages.size();++j) {
      ++stages;assert(a->stages[j].initialize==b->stages[j].initialize);assert(a->stages[j].update==b->stages[j].update);
    }
  }
  assert(found==8);assert(stages==48);
  for(std::size_t i=0;i<8;++i)assert(at1::source_ui::native_menu_specs[i].owner==legacy::native_menu_specs[i].owner);
  std::cout<<"menu registry equivalence PASS: 26 identities, 8 descriptors, 48 stages, 66 lookups\n";
}
