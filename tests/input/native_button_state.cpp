#include "native_button_state.hpp"
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <type_traits>

// Frozen lifecycle from desktop_input::State before extraction.
struct Original {
    bool held{}, pulse{}, presented{}, blocked{};
    std::uint64_t frame{}, generation{};
    void press(bool allowed) {
        if (held) return;
        held=true; blocked=!allowed;
        if (allowed) { pulse=true; presented=false; }
    }
    void release() { held=blocked=false; }
    void tap(std::uint64_t g) { pulse=true; presented=false; generation=g; }
    void suppress() { blocked=held; pulse=presented=false; }
    bool sample(std::uint64_t f) {
        if (pulse && !presented) { presented=true; frame=f; }
        else if (pulse && frame!=f) pulse=presented=false;
        return !blocked && (held || pulse);
    }
};
static_assert(sizeof(Original)==sizeof(desktop_input::ButtonState));
static_assert(alignof(Original)==alignof(desktop_input::ButtonState));
static_assert(std::is_standard_layout_v<desktop_input::ButtonState>);
static_assert(std::is_trivially_copyable_v<desktop_input::ButtonState>);
std::uint64_t cases=0;
void check(bool value) { if (!value) std::abort(); }
void walk(Original old, desktop_input::ButtonState now, int depth) {
    ++cases;
    check(old.held==now.held() && old.pulse==now.pulse() && old.generation==now.generation());
    // Sample copies: observe hidden presented/frame/blocked state without
    // perturbing the sequence being exhaustively enumerated.
    for (auto frame : {std::uint64_t(0),std::uint64_t(1),std::uint64_t(-1)}) {
        auto a=old; auto b=now;
        check(a.sample(frame)==b.sample(frame));
        check(a.sample(frame)==b.sample(frame));
        check(a.sample(frame+1)==b.sample(frame+1));
    }
    if (!depth) return;
    for (int op=0;op<10;++op) {
        auto a=old; auto b=now;
        switch(op) {
        case 0: a={}; b.reset(); break;
        case 1: a.press(true); b.press(true); break;
        case 2: a.press(false); b.press(false); break;
        case 3: a.release(); b.release(); break;
        case 4: a.suppress(); b.suppress(); break;
        case 5: a.tap(0); b.tap(0); break;
        case 6: a.tap(UINT64_MAX); b.tap(UINT64_MAX); break;
        default: { const auto f=op==7?0ull:op==8?1ull:UINT64_MAX;
            check(a.sample(f)==b.sample(f)); break; }
        }
        walk(a,b,depth-1);
    }
}
int main() { walk({}, {}, 6); std::cout << cases << " exhaustive lifecycle states\n"; }
