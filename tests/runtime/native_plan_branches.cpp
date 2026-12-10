#include "ps2/generated.hpp"
#include "ps2/system.hpp"
#include <cassert>
#include <string_view>

void register_generated_code();
#define AT1_FIXTURE_ABORT_MMIO
#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {
Options g_options;
void halt(const std::string &) { std::abort(); }
bool preempt(Cpu &) { std::abort(); }
}

int main(int argc, char **argv) {
    using namespace ps2;
    assert(argc == 2);
    const bool likely = std::string_view(argv[1]) == "likely";
    register_generated_code();
    for (unsigned depth : {0u, kMaxDepth}) for (unsigned taken : {0u, 1u}) {
        Cpu cpu{};
        cpu.pc = 0x10040;
        cpu.r[31].d[0] = kHandlerReturn;
        cpu.r[4].d[0] = likely ? taken : !taken; // original predicate has the opposite outcome
        cpu.r[10].d[0] = likely ? !taken : taken; // likely variant uses the inverted callback
        cpu.r[12].d[0] = depth;
        cpu.budget = 100;
        dispatch(cpu, 0, depth);
        assert(cpu.pc == kHandlerReturn && cpu.budget == 94);
        assert(cpu.r[5].w[0] == (!likely || taken));
        assert(cpu.r[6].w[0] == !taken && cpu.r[8].w[0] == taken);
        assert(cpu.r[7].w[0] == 1 && cpu.r[11].w[0] == 1 && cpu.r[13].w[0] == 1);
    }
}
