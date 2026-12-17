// Run the generated dispatch, not an interpreter or a reimplemented switch.
#include "ps2/generated.hpp"
#include "ps2/system.hpp"
#include <cassert>
#include <cstdlib>
#include <string_view>

void register_generated_code();
#define AT1_FIXTURE_ABORT_MMIO
#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {
Options g_options;
std::string stop_reason;
void halt(const std::string &reason) { stop_reason = reason; }
}

int main(int argc, char **argv) {
    using namespace ps2;
    assert(argc == 2);
    const std::string_view mode(argv[1]);
    const bool bounded = mode.ends_with("bounded");
    const bool exact_budget = mode.starts_with("inline-");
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
        if (mode.starts_with("hop-")) assert(c.r[7].d[0] == (in_range ? 0u : 1u));
        if (!bounded && in_range) {
            assert(stop_reason.starts_with("missing code at "));
            if (exact_budget) assert(c.budget == 89);
            continue;
        }
        assert(stop_reason.empty() && c.pc == kHandlerReturn);
        assert(c.r[2].d[0] == (id == 7 ? 0x11u : id == 8 ? 0x22u : 0x99u));
        assert(c.r[5].d[0] == (in_range ? 1u : 0u));
        if (exact_budget) assert(c.budget == (in_range ? 84 : 93));
    }
}
