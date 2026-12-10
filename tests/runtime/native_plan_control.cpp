#include "ps2/generated.hpp"
#include "ps2/system.hpp"
#include <cassert>

void register_generated_code();
#define AT1_FIXTURE_ABORT_MMIO
#include "../fixtures/ee_ram_only.hpp"
namespace ps2 {
Options g_options;
void halt(const std::string &) { std::abort(); }
bool preempt(Cpu &) { std::abort(); }
}

int main() {
    using namespace ps2;
    register_generated_code();
    assert(!has_code(0x10048)); // a local target never becomes a dispatch entry
    for (unsigned depth : {0u, kMaxDepth}) {
        for (unsigned skip : {0u, 1u}) {
            Cpu cpu{};
            cpu.pc = 0x10040;
            cpu.r[4].d[0] = skip;
            cpu.r[31].d[0] = kHandlerReturn;
            cpu.budget = 100;
            dispatch(cpu, 0, depth);
            for (unsigned step = 0; cpu.pc != kHandlerReturn && step < 8; ++step) dispatch(cpu, 0, 0);
            assert(cpu.pc == kHandlerReturn && cpu.r[5].w[0] == 2 && cpu.r[20].w[0] == 3);
            assert(cpu.r[7].w[0] == 1-skip && cpu.r[8].w[0] == 1-skip && cpu.r[9].w[0] == 1);
            assert(cpu.r[21].w[0] == skip && cpu.budget == (skip ? 87 : 85));
        }
        Cpu wrapped{};
        wrapped.pc = 0x14010;
        wrapped.r[31].d[0] = kHandlerReturn;
        wrapped.budget = 100;
        dispatch(wrapped, 0, depth);
        for (unsigned step = 0; wrapped.pc != kHandlerReturn && step < 4; ++step) dispatch(wrapped, 0, 0);
        assert(wrapped.pc == kHandlerReturn && wrapped.budget == 92);
        assert(wrapped.r[5].w[0] == 1 && wrapped.r[24].w[0] == 1);
    }
}
