#ifndef AT1_ITEMS_KERNEL_HOST_HPP
#define AT1_ITEMS_KERNEL_HOST_HPP

#include <cstring>
#include <stdexcept>
#include <thread>

void category_move_native(ps2::Cpu&,unsigned,unsigned);
// Production kernel included by Python; only HW/clock/renderer endpoints are
// controlled. Native setter/clamp/mapping/selector and coordinator are real.
namespace ps2 {
Cpu g_cpu{}; Options g_options{};
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};
#define LOAD(N,T) T slow_ld##N(std::uint32_t){throw std::runtime_error("IO load");}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(std::uint32_t,T){throw std::runtime_error("IO store");}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
static bool stopped=false;static unsigned pending_hw=0, dispatch_mode=0, dispatch_count=0;
static std::uint64_t tick=10;
std::uint64_t frame_count(){return tick;} std::uint64_t frames_run(){return tick;}
bool halted(){return stopped;}void halt(const std::string&){stopped=true;}
bool has_code(std::uint32_t){return true;}
bool preempt(Cpu&){throw std::runtime_error("bounded setter attempted preemption");}
namespace hw {std::uint32_t intc_pending(){return pending_hw;}std::uint32_t dmac_pending(){return 0;}}
}
#ifdef AT1_TEST_WIDE_PACKETS
namespace ps2 { void breakpoint(Cpu&,std::uint32_t) {throw std::runtime_error("unexpected EE breakpoint");} }
using namespace ps2;
bool packet_mode=false;
void caps(Cpu&,unsigned);void fill(Cpu&,unsigned);void strip(Cpu&,unsigned);
void unit_0003(Cpu &c,unsigned e,unsigned){if(e==251)throw std::runtime_error("admitted row emitted local scissor");c.pc=c.r[31].w[0];}
void unit_0004(Cpu &c,unsigned,unsigned){c.pc=c.r[31].w[0];}
void unit_0001(Cpu&,unsigned,unsigned){throw std::runtime_error("unexpected DMA flush");}
#endif

namespace selector_fixture {
using namespace ps2;

inline bool apply_dispatch_fault(Cpu &c) {
    ++dispatch_count;
    switch (dispatch_mode) {
    case 1:
        c.pc |= kUnwind;
        return true;
    case 2:
        ++kernel::current()->wait_id;
        break;
    case 3:
        c.budget -= 193;
        c.pc = c.r[31].w[0];
        return true;
    case 4:
        throw std::runtime_error("controlled partial dispatch");
    }
    return false;
}

inline void reset_cpu(unsigned stack_center, unsigned stack, unsigned pc, unsigned widget) {
    using namespace ps2::kernel;
    stopped = false;
    pending_hw = dispatch_mode = 0;
    g_text_call = g_recipe_call = g_in_handler = g_reschedule = false;
    g_guest_calls.clear();
    g_pending_alarms.clear();
    g_threads.clear();
    Thread thread;
    thread.id = 1;
    thread.status = kRun;
    thread.stack = stack_center - 0x10000;
    thread.stack_size = 0x20000;
    g_threads[1] = thread;
    g_current = 1;
    g_ee_thread = std::this_thread::get_id();
    std::memset(&g_cpu, 0x5a, sizeof g_cpu);
    g_cpu.r[28].sd[0] = 0xa7ea70;
    g_cpu.r[29].sd[0] = stack;
    g_cpu.r[31].sd[0] = g_cpu.pc = pc;
    g_cpu.r[15].sd[0] = static_cast<std::int16_t>(ld16(widget + 1088));
    g_cpu.cop0[12] = 0x70010c01;
    g_cpu.budget = 192;
}

inline void setup_items_cpu(unsigned owner, unsigned widget) {
    kernel::g_battle_call = false;
    const auto stack = owner - 96;
    reset_cpu(owner, stack, 0x2c4ad0, widget);
    g_cpu.r[17].sd[0] = owner;
    g_cpu.r[16].sd[0] = owner + 1524;
    st32(stack + 32, 0x13cd18);
    st32(stack + 80, 0x2c54b0);
}

inline Cpu draw_cpu(unsigned widget, unsigned stack, unsigned caller) {
    Cpu c{};
    c.budget = 1000000;
    c.r[4].w[0] = 0x100;
    c.r[5].w[0] = widget;
    c.r[29].w[0] = stack;
    c.r[31].w[0] = 0x14278c;
    st32(stack + 16, 0x31ae04);
    st32(stack + 32, caller);
    return c;
}
}
#endif
