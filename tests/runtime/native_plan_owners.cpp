#include "ps2/generated.hpp"
#include "ps2/system.hpp"
#include "native_plan_probe.hpp"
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
    assert(native_probe::asset_registrations == 1); // include is confined to its source unit
    register_generated_code();
    assert(!has_code(0x10074)); // a newly targeted local label does not acquire a dispatch ID
    for (unsigned depth : {0u, kMaxDepth}) {
        for (unsigned entry : {0x10060u, 0x10064u, 0x10070u, 0x13ffcu, 0x14000u, 0x10040u}) {
            Cpu cpu{};
            cpu.pc = entry;
            cpu.r[4].d[0] = 1;
            cpu.r[31].d[0] = kHandlerReturn;
            cpu.budget = 100;
            dispatch(cpu, 0, depth);
            assert(cpu.pc == kHandlerReturn && cpu.budget == 97);
            assert(cpu.r[20].w[0] == (entry == 0x10040 ? 0x10074 : entry));
            assert(cpu.r[21].w[0] == depth && cpu.r[22].w[0] == 1);
            assert(!cpu.r[2].w[0] && !cpu.r[5].w[0]); // no retired source instruction executed
        }
        for (unsigned target : {0u, 0x100c0u, 0x14010u}) {
            Cpu cpu{};
            cpu.pc = 0x100a0;
            cpu.r[4].d[0] = target;
            cpu.r[31].d[0] = kHandlerReturn;
            cpu.budget = 100;
            dispatch(cpu, 0, depth);
            assert(cpu.pc == (target ? kHandlerReturn : (0x100a0 | kUnwind)));
            assert(cpu.budget == (target ? 92 : 97));
            assert(cpu.r[5].w[0] == (target == 0x14010));
            assert(cpu.r[2].w[0] == (target == 0x100c0 ? 0x44 : target == 0x14010 ? 0x22 : 0));
        }
        Cpu invalid{};
        invalid.pc = 0x100a0;
        invalid.r[4].w[0] = 0x10040;
        bool refused = false;
        try { dispatch(invalid, 0, depth); }
        catch (const std::runtime_error &) { refused = true; }
        assert(refused);
    }
}
