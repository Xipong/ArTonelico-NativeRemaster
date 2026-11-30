#include "at1_source_menu_registry.hpp"
#include <algorithm>
#include <cassert>
#include <iostream>
#include <limits>
#include <set>
#include <vector>
using ps2::at1_desktop_pointer::Owner;
int main() {
    using namespace at1::source_ui;
    std::vector<Owner> owners;
    for(const auto &spec:native_menu_specs)owners.push_back(spec.owner);
    assert(!owners.empty());
    std::reverse(owners.begin(),owners.end());
    std::set<Owner> visited;
    for(const auto owner:owners){
        const auto *spec=native_menu_spec(owner);
        assert(spec && spec->owner==owner && visited.insert(owner).second);
        const auto *begin=native_menu_draw_spec(spec->callbacks[3]);
        const auto *complete=native_menu_draw_spec(spec->draw.complete_pc);
        assert(begin && complete && begin->owner==owner && complete->owner==owner);
        assert(begin->object_bytes==spec->object_bytes && complete->callbacks==spec->callbacks);
        // Both observable draw events must recover the same source owner after
        // unrelated lookups; physical table order and pointer identity are free.
        assert(!native_menu_draw_spec(0));
        const auto *again=native_menu_draw_spec(spec->callbacks[3]);
        assert(again && again->owner==owner);
    }
    assert(!native_menu_spec(Owner::none));
    assert(!native_menu_spec(static_cast<Owner>(std::numeric_limits<int>::max())));
    assert(!native_menu_draw_spec(std::numeric_limits<std::uint32_t>::max()));
    // Retail draw callbacks are external guest entry points, independent of
    // the registry's representation and enum storage choices.
    assert(native_menu_draw_spec(0x2dbba8)->owner==Owner::shop);
    assert(native_menu_draw_spec(0x2dbd68)->owner==Owner::shop);
    assert(native_menu_draw_spec(0x30dafc)->owner==Owner::equipment);
    std::cout<<"menu registry actions PASS: lookup, draw completion, unknown owner\n";
}
