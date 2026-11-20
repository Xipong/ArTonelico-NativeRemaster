// Run the generated dispatch, not an interpreter or a reimplemented switch.
#include "ps2/generated.hpp"
#include "ps2/system.hpp"
#include <cassert>
#include <cstdlib>
#include <string_view>

void register_generated_code();
namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize]{};
alignas(64) std::uint8_t g_spr[16384]{};
Options g_options;
std::string stop_reason;
bool g_watch_on = false;
std::uint32_t g_watch_base, g_watch_end;
void watch_hit(std::uint32_t, std::uint32_t, const char *) { std::abort(); }
std::uint32_t slow_ld32(std::uint32_t) { std::abort(); }
void halt(const std::string &reason) { stop_reason = reason; }
namespace ee::live { bool translate_missing(std::uint32_t) { return false; } }
}

int main(int argc, char **argv) {
    using namespace ps2;
    assert(argc == 2);
    const bool bounded = std::string_view(argv[1]) == "bounded";
    register_generated_code();
    assert(has_code(0x10060) == bounded && has_code(0x14010) == bounded);
    assert(!has_code(0x100A0) && !has_code(0x100C0));
    st32(0x1FFF8, 0x100A0);
    st32(0x1FFFC, 0x10060);
    st32(0x20000, 0x14010);
    st32(0x20004, 0x100C0);
    for (const auto id : {6u, 7u, 8u, 9u}) {
        const bool in_range = id == 7 || id == 8;
        Cpu c{};
        c.pc = 0x10000;
        c.r[4].d[0] = id;
        c.r[31].d[0] = kHandlerReturn;
        c.budget = 100;
        stop_reason.clear();
        dispatch(c, 0, 0);
        assert(c.r[6].d[0] == (in_range ? 1u : 0u));
        if (!bounded && in_range) {
            assert(stop_reason.starts_with("missing code at "));
            assert(c.budget == 89);
            continue;
        }
        assert(stop_reason.empty() && c.pc == kHandlerReturn);
        assert(c.r[2].d[0] == (id == 7 ? 0x11u : id == 8 ? 0x22u : 0x99u));
        assert(c.r[5].d[0] == (in_range ? 1u : 0u));
        assert(c.budget == (in_range ? 84 : 93));
    }
}
