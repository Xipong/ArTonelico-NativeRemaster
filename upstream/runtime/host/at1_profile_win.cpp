#include "at1_profile.hpp"
#include "profile_symbols_win.hpp"
#include "ps2/system.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <timeapi.h>

#include "at1_ee_cpu_trace.hpp"
#include <cstdlib>
#include <functional>
#include <memory>
#include <utility>

namespace {
std::unique_ptr<at1::ee_cpu_trace::Trace> g_ee_cpu_trace;
DWORD g_window_thread_id{};
std::uintptr_t g_window_stack_base{};
std::function<void()> g_ee_previous_vblank;
}

void register_at1_render_trace_target() {
    g_window_thread_id = GetCurrentThreadId();
    g_window_stack_base = reinterpret_cast<std::uintptr_t>(reinterpret_cast<const NT_TIB *>(NtCurrentTeb())->StackBase);
}

bool start_at1_ee_cpu_trace() {
    const char *config = std::getenv("AT1_RENDER_CPU_TRACE");
    const bool render = config && *config;
    if (!render) config = std::getenv("AT1_EE_CPU_TRACE");
    if (!config || !*config) return false;
    const auto range = at1::ee_cpu_trace::Range::parse(config);
    if (!range) {
        std::fputs("[at1-ee-cpu] invalid range; expected first:last (2 or later, at most 8 sources)\n", stderr);
        return false;
    }
    auto trace = std::make_unique<at1::ee_cpu_trace::Trace>(range);
    const bool started = render ? g_window_thread_id && trace->start_render(g_window_thread_id, g_window_stack_base)
                                : trace->start(ps2::g_cpu.pc, ps2::g_cpu.r[31].w[0]);
    if (!started) {
        std::fputs("[at1-cpu] could not start requested thread sampler\n", stderr);
        return false;
    }
    g_ee_cpu_trace = std::move(trace);
    g_ee_previous_vblank = std::move(ps2::g_options.on_vblank);
    ps2::g_options.on_vblank = []() {
        const auto frame = ps2::frame_count();
        g_ee_cpu_trace->before_callback(frame);
        if (g_ee_previous_vblank) g_ee_previous_vblank();
        g_ee_cpu_trace->after_callback(frame);
    };
    return true;
}

void write_at1_ee_cpu_trace() {
    ps2::g_options.on_vblank = std::move(g_ee_previous_vblank);
    g_ee_cpu_trace->stop();
    host_profile::Symbols symbols;
    g_ee_cpu_trace->finish(stderr, symbols.image.begin, symbols.image.end, [&](std::uintptr_t pc) {
        return symbols.describe(pc);
    });
    g_ee_cpu_trace.reset();
}
